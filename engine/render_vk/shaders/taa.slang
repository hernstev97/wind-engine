#include "srgb.slang"
#include "tonemap_agx.slang"

struct Reprojection {
    float4 x, y, z;
    float nearClip, farClip;
    uint packedSize, features;
};
[[vk::push_constant]] ConstantBuffer<Reprojection> camera;
uint2 imageSize() { return uint2(camera.packedSize >> 16, camera.packedSize & 0xffff); }
bool enabled(uint flag) { return (camera.features & flag) != 0; }

[[vk::binding(13,0)]] Texture2D<float> depthBuffer;
[[vk::binding(8,0)]] SamplerState linearSampler;
[[vk::binding(19,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> finalColor;

[[vk::binding(39,0)]] Texture2D<float4> history;
[[vk::binding(40,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> nextHistory;
[[vk::binding(41,0)]] Texture2D<float4> current;
[[vk::binding(42,0)]] Texture2D<uint> objectId;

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
    bool reactive = water || id == 8 || id == 9 || id == 10 ||
        (enabled(2048) && (id == 7 || (id & 0xc0000000u) == 0xc0000000u));
    bool grass = (id & 0x60000000u) == 0x20000000u;
    float3 color = current[at].rgb;
    float3 detail = 0;
    if (enabled(1024) && reactive) {
        // No history survives rejection. Only the four axial neighbours
        // enter the same subpixel correction as on a disocclusion.
        int2 p = int2(at), last = int2(imageSize())-1;
        float3 dx = limitedSlope(current[max(0,p-int2(1,0))].rgb,color,
                                 current[min(last,p+int2(1,0))].rgb);
        float3 dy = limitedSlope(current[max(0,p-int2(0,1))].rgb,color,
                                 current[min(last,p+int2(0,1))].rgb);
        float2 offset = float2(int(camera.features << 8) >> 24, int(camera.features) >> 24) / 256.0;
        color = max(0,color + dx*offset.x + dy*offset.y);
    } else if (enabled(1024)) {
        // Both history and output use the unjittered pixel centre.
        float2 uv = (float2(at)+.5) / float2(imageSize());
        float4 p = float4((2*uv-1)*z,z,1);
        float prevZ = dot(p,camera.z);
        float2 oldUV = .5 + .5 * float2(dot(p,camera.x),dot(p,camera.y)) / max(prevZ,camera.nearClip);
        float2 border = .5 / float2(imageSize());
        // For identical cameras Catmull-Rom has one nonzero tap, including
        // on jittered frames (history is stored at pixel centres).
        float4 old;
        float tag;
        if (enabled(4096)) {
            old = history[at];
            tag = old.a;
        } else {
            old = historyAt(clamp(oldUV,border,1-border));
            tag = history[int2(clamp(oldUV,border,1-border)*float2(imageSize()))].a;
        }
        float3 mean = 0, moment = 0;
        float3 dx = 0, dy = 0;
        [unroll] for (int j=-1; j<=1; ++j) {
            [unroll] for (int i=-1; i<=1; ++i) {
                int2 p = clamp(int2(at)+int2(i,j),0,int2(imageSize())-1);
                float3 rgb = current[p].rgb;
                if (j == 0 && i == -1) dx = rgb;
                if (j == 0 && i == 1) dx = limitedSlope(dx,color,rgb);
                if (i == 0 && j == -1) dy = rgb;
                if (i == 0 && j == 1) dy = limitedSlope(dy,color,rgb);
                float3 sample = toYCoCg(rgb);
                mean += sample;
                moment += sample*sample;
            }
        }
        mean /= 9;
        float3 sigma = sqrt(max(0,moment/9-mean*mean));
        float3 clipped = fromYCoCg(clamp(toYCoCg(old.rgb),mean-1.35*sigma,mean+1.35*sigma));
        bool inside = prevZ > camera.nearClip && all(oldUV >= 3*border) && all(oldUV < 1-3*border);
        // Correct the subpixel shift with a centred finite difference.
        float2 offset = float2(int(camera.features << 8) >> 24, int(camera.features) >> 24) / 256.0;
        float3 local = fromYCoCg(mean);
        float3 fresh = max(0,color + dx*offset.x + dy*offset.y);
        // Sample-zero depth flips between thin blades and their background.
        // Do not mistake these coverage changes for a moving rigid object.
        bool foliage = grass || tag < 0;
        bool valid = tag > -camera.farClip-1 && old.a >= -camera.farClip &&
                     (foliage || abs(tag-prevZ) < max(.035,.025*prevZ));
        if (inside && valid) {
            color = lerp(fresh,max(0,clipped),foliage ? .9 : .78);
            // Bound the negative sharpening lobe against the centre, too.
            // Specular neighbours may be orders of magnitude brighter.
            detail = .18*(color-min(local,2*color));
        } else color = fresh;
    }
    // Never feed sharpened values or display-referred colours back.
    nextHistory[at] = float4(color,reactive ? -4096 : (grass ? -z : z));
    float3 hdr = max(0,color+detail);
    finalColor[at] = float4(enabled(16) ? agx(hdr) : srgb(hdr),1);
}
