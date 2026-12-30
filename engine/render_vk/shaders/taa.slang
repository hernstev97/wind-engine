struct Reprojection {
    float4 x, y, z;
    float nearClip, farClip;
    uint packedSize, features;
};
[[vk::push_constant]] ConstantBuffer<Reprojection> camera;
uint2 imageSize() { return uint2(camera.packedSize >> 16, camera.packedSize & 0xffff); }
bool enabled(uint flag) { return (camera.features & flag) != 0; }

#include "immersion.slang"

[[vk::binding(13,0)]] Texture2D<float> depthBuffer;
[[vk::binding(8,0)]] SamplerState linearSampler;
[[vk::binding(63,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> lensInput;

[[vk::binding(39,0)]] Texture2D<float4> history;
[[vk::binding(40,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> nextHistory;
[[vk::binding(41,0)]] Texture2D<float4> current;
[[vk::binding(42,0)]] Texture2D<uint> objectId;

// Exact integer history, always point sampled. FP16 alpha is exclusively
// positive metric depth, including on moving surfaces and blades.
[[vk::binding(54,0)]] Texture2D<uint> previousClass;
[[vk::binding(55,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> nextClass;
static const uint stableTag = 0, grassTag = 1, sprayTag = 2, liquidTag = 3, movingTag = 4;

float3 toYCoCg(float3 c) {
    return float3(dot(c,float3(.25,.5,.25)), .5*(c.r-c.b), .5*c.g-.25*(c.r+c.b));
}
float3 fromYCoCg(float3 c) {
    return float3(c.x+c.y-c.z, c.x+c.z, c.x-c.y-c.z);
}

// Five bilinear taps approximate separable Catmull-Rom. Merge the two
// central weights on each axis and omit the four low-weight corners.
// Keep metadata on the central footprint, outside the negative lobes.
float4 historyAt(float2 uv) {
    float2 size = float2(imageSize());
    float2 pixel = uv*size-.5;
    float2 t = frac(pixel);
    float2 base = floor(pixel)+.5;
    float2 left = -.5*t*(1-t)*(1-t);
    float2 right = -.5*t*t*(1-t);
    float2 mid = 1-left-right;
    float2 offset = t*(.5+t*(2-1.5*t))/mid;
    float2 center = (base+offset)/size;
    float2 lo = (base-1)/size;
    float2 hi = (base+2)/size;
    float4 h = history.SampleLevel(linearSampler,center,0);
    float3 sum = h.rgb*mid.x*mid.y;
    sum += history.SampleLevel(linearSampler,float2(lo.x,center.y),0).rgb*left.x*mid.y;
    sum += history.SampleLevel(linearSampler,float2(hi.x,center.y),0).rgb*right.x*mid.y;
    sum += history.SampleLevel(linearSampler,float2(center.x,lo.y),0).rgb*left.y*mid.x;
    sum += history.SampleLevel(linearSampler,float2(center.x,hi.y),0).rgb*right.y*mid.x;
    return float4(sum/(mid.x+mid.y-mid.x*mid.y),h.a);
}

// Limit the reconstruction slope at local extrema. A narrow HDR sun
// reflection next to dark water must not subtract more than the radiance
// of the receiving pixel when the Halton offset changes sign.
float3 limitedSlope(float3 left, float3 center, float3 right) {
    float3 a = center-left, b = right-center;
    return select(a*b > 0, sign(a)*min(abs(a+b)*.5, 2*min(abs(a),abs(b))), 0);
}

// Ignore the per-pixel optical diagnostics in the packed surface ID.
uint surfaceClass(uint id) {
    if ((id & 0x60000000u) != 0) return id;
    uint surface = id & 255;
    return surface == 0x82 || surface == 9 ? 2 : surface;
}

// Average subpixel coverage in a bounded radiance space. A sun glint
// should not carry hundreds of times the weight of the adjacent rock.
float3 coverageMix(float3 a, float3 b, float weight) {
    float x = dot(a,float3(.25,.5,.25)), y = dot(b,float3(.25,.5,.25));
    float wa = (1-weight)*(.18+y), wb = weight*(.18+x);
    return lerp(a,b,wb/(wa+wb));
}

[shader("compute")]
[numthreads(16,8,1)]
void taaMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= imageSize())) return;
    float z = camera.nearClip * camera.farClip /
              (camera.farClip - depthBuffer[at]*(camera.farClip-camera.nearClip));
    uint id = objectId[at];
    // Robot joints and moving placements (including the ball and released
    // deck) have no camera-only correspondence. Reject them on BOTH sides.
    // Refraction and the displaced free surface also have no rigid
    // reprojection. Exclude placement and grass IDs with the same low byte.
    bool water = (id & 0x600000ffu) == 0x82;
    uint kind = surfaceClass(id);
    bool spray = kind == 10;
    bool liquid = water || id == 9;
    bool reactive = liquid || id == 8 || spray ||
        (enabled(2048) && (id == 7 || (id & 0xc0000000u) == 0xc0000000u));
    bool grass = (id & 0x60000000u) == 0x20000000u;
    float3 color = current[at].rgb;
    float3 detail = 0;
    // Spray is a translucent moving layer. Reject its footprint on both
    // arrival and departure, even when the underlying surface is water.
    uint tagOut = reactive ? (spray ? sprayTag : liquid ? liquidTag : movingTag)
                           : (grass ? grassTag : stableTag);
    uint prior = 7; // No usable history coordinate.
    bool accepted = false;
    bool resolved = enabled(4096) && !enabled(8192);
    bool wet = nearHeight(at)<0;
    bool eyeWet = immersion[0].y<0;
    bool guard = immersion[0].z>0;
    uint medium = (uint(wet)<<7) | (uint(guard)<<8) | (uint(eyeWet)<<9);
    // Discard both the feedback and the extra two-frame display filter.
    // The guard covers the clipped interface on entry and on departure.
    bool reset = guard || (enabled(1024) && ((previousClass[at]^medium)&896u)!=0);
    if (reset) {
        tagOut = movingTag;
    } else if (enabled(1024) && enabled(4096) && enabled(8192) &&
        (spray || liquid || grass || kind == 1 || kind == 6 || kind == 11 || id == 0)) {
        // At a fixed camera the unjittered footprint is exactly one texel.
        // A silhouette can alternate between water and rock every frame.
        // Keep both contributors, but never moving object history.
        int2 p = int2(at), last = int2(imageSize())-1;
        int2 l = max(0,p-int2(1,0)), r = min(last,p+int2(1,0));
        int2 b = max(0,p-int2(0,1)), t = min(last,p+int2(0,1));
        float3 left = current[l].rgb, right = current[r].rgb;
        float3 bottom = current[b].rgb, top = current[t].rgb;
        float2 offset = float2(int(camera.features << 8) >> 24, int(camera.features) >> 24) / 256.0;
        float3 fresh = max(0,color + limitedSlope(left,color,right)*offset.x
                                   + limitedSlope(bottom,color,top)*offset.y);
        float4 old = history[at];
        uint tag = previousClass[at]&7;
        prior = tag;
        uint4 neighbours = uint4(surfaceClass(objectId[l]),surfaceClass(objectId[r]),
                                 surfaceClass(objectId[b]),surfaceClass(objectId[t]));
        bool edge = any(neighbours != kind);
        // The axial samples already belong to the slope estimate. Complete
        // the footprint with just the four missing corners, in raster order.
        float3 taps[9] = {
            current[int2(l.x,b.y)].rgb,bottom,current[int2(r.x,b.y)].rgb,
            left,color,right,
            current[int2(l.x,t.y)].rgb,top,current[int2(r.x,t.y)].rgb
        };
        float3 lo = toYCoCg(color), hi = lo;
        float3 spatial = 0;
        [unroll] for (int i=0; i<9; ++i) {
            float3 sample = toYCoCg(taps[i]);
            spatial += sample;
            lo = min(lo,sample);
            hi = max(hi,sample);
        }
        float3 clipped = max(0,fromYCoCg(clamp(toYCoCg(old.rgb),lo,hi)));
        bool boundary = edge || liquid != (tag == liquidTag) || grass != (tag == grassTag);
        bool valid = tag == liquidTag || tag == stableTag || tag == grassTag;
        if (valid && !spray) {
            accepted = true;
            // Integrate subpixel silhouettes, but keep the rapidly changing
            // radiance inside the water close to the latest observation.
            color = coverageMix(boundary ? color : fresh,clipped,
                                boundary ? .9 : (liquid ? .22 : .8));
        } else if (!spray) color = fresh;
        if (valid || tag == sprayTag) {
            // A two-sample box cancels alternating jitter even when an
            // entire neighbourhood changes together. Apply it only to the
            // display, never to the feedback buffer. Clip departed spray
            // against the newly exposed solid before averaging radiance.
            bool exposed = tag == sprayTag && !spray && !liquid;
            detail = .5*((exposed ? clipped : old.rgb)-color);
            if (enabled(16384)) {
                if (water && !boundary && valid) {
                    // Apply the same two-frame box to the local mean and
                    // the centre. This leaves its zero at Nyquist intact.
                    float3 lastMean = .25*(history[l].rgb+history[r].rgb+
                                           history[t].rgb+history[b].rgb);
                    float3 mean = .5*(lastMean+.25*(left+right+bottom+top));
                    float3 centre = color+detail;
                    float3 contrast = (centre-mean)/(.025+centre+mean);
                    // Preserve low-contrast lace, but don't amplify
                    // undersampled sun glints or alternating dark troughs.
                    float variation = abs(toYCoCg(centre-mean).x) /
                                      (.025+toYCoCg(centre+mean).x);
                    float glint = smoothstep(.55,1.8,max(hi.x,toYCoCg(centre).x));
                    float limit = max(glint,smoothstep(.22,.62,variation));
                    float3 fine = centre*clamp(.82*contrast,-.22,.22);
                    detail += lerp(fine,.32*(min(mean,centre*2)-centre),limit);
                } else if (spray || tag==sprayTag) {
                    // A translucent fragment can straddle a rock silhouette.
                    // Estimate its coverage from the current footprint. Do
                    // not feed any departed droplet into exposed rock.
                    float3 mean = max(0,fromYCoCg(spatial/9));
                    float3 filtered = coverageMix(color,mean,.75);
                    bool revealRock = exposed && kind == 6;
                    bool coverRock = spray && tag == stableTag && any(neighbours == 6);
                    if (revealRock || coverRock) {
                        // Resolve the same solid footprint on both sides of
                        // a spray/rock transition. A single bright tap across
                        // a crevice must not seed the next frame's rock.
                        float4 w = float4(neighbours == 6);
                        float3 x0 = w.x*left, x1 = w.y*right;
                        float3 y0 = w.z*bottom, y1 = w.w*top;
                        float3 centre = revealRock ? color : 0;
                        float3 sum = x0+x1+y0+y1+centre;
                        float samples = dot(w,float4(1))+float(revealRock);
                        float3 peak = max(centre,max(max(x0,x1),max(y0,y1)));
                        float3 rock = samples >= 3 ? (sum-peak)/(samples-1) : sum/samples;
                        if (revealRock) {
                            color = rock;
                            detail = 0;
                        } else {
                            // Store the actual subpixel footprint on arrival.
                            // The next spray sample must not see an entire
                            // bright texel where only a fraction was covered.
                            float3 base = min(old.rgb,rock);
                            color = coverageMix(filtered,base,.75);
                            detail = 0;
                        }
                    } else if (exposed) detail = filtered-color;
                    else if (spray && tag == sprayTag)
                        detail = coverageMix(filtered,old.rgb,.5)-color;
                    else detail = .5*(filtered+old.rgb)-color;
                }
            }
        }
    } else if (enabled(1024) && reactive && !resolved) {
        // No history survives rejection. Only the four axial neighbours
        // enter the same subpixel correction as on a disocclusion.
        int2 p = int2(at), last = int2(imageSize())-1;
        float3 dx = limitedSlope(current[max(0,p-int2(1,0))].rgb,color,
                                 current[min(last,p+int2(1,0))].rgb);
        float3 dy = limitedSlope(current[max(0,p-int2(0,1))].rgb,color,
                                 current[min(last,p+int2(0,1))].rgb);
        float2 offset = float2(int(camera.features << 8) >> 24, int(camera.features) >> 24) / 256.0;
        color = max(0,color + dx*offset.x + dy*offset.y);
    } else if (enabled(1024) && !reactive) {
        // Both history and output use the unjittered pixel centre.
        float4 old;
        float depth, prevZ;
        uint tag;
        bool inside;
        if (enabled(4096)) {
            // Held frames use one nonzero Catmull-Rom tap. Apply the
            // same one-texel guard without reconstructing the projection.
            old = history[at];
            depth = old.a;
            tag = previousClass[at]&7;
            prevZ = z;
            inside = z > camera.nearClip && all(at >= 1) && all(at+2 < imageSize());
        } else {
            float2 uv = (float2(at)+.5) / float2(imageSize());
            float4 p = float4((2*uv-1)*z,z,1);
            prevZ = dot(p,camera.z);
            float2 oldUV = .5 + .5 * float2(dot(p,camera.x),dot(p,camera.y)) / max(prevZ,camera.nearClip);
            float2 border = .5 / float2(imageSize());
            inside = prevZ > camera.nearClip && all(oldUV >= 0) && all(oldUV < 1);
            float2 safe = clamp(oldUV,border,1-border);
            // The outer Catmull-Rom taps would wrap on this sampler. Use
            // the clamped central bilinear footprint there, still rejecting
            // disocclusions and coordinates outside the previous frame.
            if (any(safe < 3*border) || any(safe >= 1-3*border))
                old = history.SampleLevel(linearSampler,safe,0);
            else old = historyAt(safe);
            int2 nearest = int2(safe*float2(imageSize()));
            depth = history[nearest].a;
            tag = previousClass[nearest]&7;
        }
        float3 mean = 0, moment = 0;
        float3 left = 0, right = 0, bottom = 0, top = 0;
        [unroll] for (int j=-1; j<=1; ++j) {
            [unroll] for (int i=-1; i<=1; ++i) {
                int2 p = clamp(int2(at)+int2(i,j),0,int2(imageSize())-1);
                float3 rgb = current[p].rgb;
                if (j == 0 && i == -1) left = rgb;
                if (j == 0 && i == 1) right = rgb;
                if (i == 0 && j == -1) bottom = rgb;
                if (i == 0 && j == 1) top = rgb;
                float3 sample = toYCoCg(rgb);
                mean += sample;
                moment += sample*sample;
            }
        }
        mean /= 9;
        float3 sigma = sqrt(max(0,moment/9-mean*mean));
        // Sample-zero depth flips between thin blades and their background.
        // Do not mistake these coverage changes for a moving rigid object.
        bool foliage = grass || tag == grassTag;
        float clipK = (foliage && enabled(8192)) ? 2.1 : 1.35;
        float3 clipped = fromYCoCg(clamp(toYCoCg(old.rgb),mean-clipK*sigma,mean+clipK*sigma));
        // Correct the subpixel shift with a centred finite difference.
        float2 offset = float2(int(camera.features << 8) >> 24, int(camera.features) >> 24) / 256.0;
        float3 local = fromYCoCg(mean);
        // MSAA resolves held frames without projection jitter.
        float3 fresh = color;
        if (!resolved) {
            fresh = max(0,color + limitedSlope(left,color,right)*offset.x
                                + limitedSlope(bottom,color,top)*offset.y);
        }
        bool valid = (tag == stableTag || tag == grassTag) &&
                     (foliage || abs(depth-prevZ) < max(.035,.025*prevZ));
        if (inside) prior = tag;
        if (inside && valid) {
            accepted = true;
            color = lerp(fresh,max(0,clipped),foliage ? (enabled(8192) ? .93 : .9) : .78);
            // Bound the negative sharpening lobe against the centre, too.
            // Specular neighbours may be orders of magnitude brighter.
            detail = foliage ? 0 : .18*(color-min(local,2*color));
        } else color = fresh;
    }
    // Never feed sharpened values or display-referred colours back.
    nextHistory[at] = float4(color,z);
    // A synchronized readback can audit the exact reprojection decision.
    // Upper bits are diagnostics and must never propagate into classification.
    nextClass[at] = medium | tagOut | (prior<<3) | (accepted ? 64 : 0);
    lensInput[at] = float4(clamp(color+detail,0,65504),1);
}
