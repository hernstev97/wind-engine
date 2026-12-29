[[vk::binding(13,0)]] Texture2D<float> depthBuffer;
[[vk::binding(14,0)]] Texture2D<float4> geometryBuffer;
[[vk::binding(15,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> rawVisibility;
[[vk::binding(16,0)]] Texture2D<float4> visibility;
[[vk::binding(17,0)]] Texture2D<float4> directBuffer;

float distanceAt(int2 at) {
    float depth = depthBuffer[at];
    return camera.nearClip * camera.farClip / (camera.farClip - depth*(camera.farClip-camera.nearClip));
}

// Specialize the native 16-tap path. With fixed strata the compiler can
// issue the independent depth fetches together, including opposite sides.
void sampleHorizon(int2 at, float3 center, float2 pixelScale, float3 normal, float3 v, float2 axis,
                   float pixels, float radius, float jitter, int step, int steps, int phase,
                   float2 flat, inout float2 horizon) {
    bool stagger = steps == 6 && step >= 2;
    [ForceUnroll] for (int side = 0; side < 2; ++side) {
        int stratum = step + (stagger ? (side ^ phase) : 0);
        float u = (stratum + jitter) / steps;
        float2 offset = axis * (1.5 + u*u * pixels);
        int2 delta = int2(round(side == 0 ? -offset : offset));
        int2 sampleAt = at + delta;
        int2 tap = clamp(sampleAt,0,int2(imageSize())-1);
        float z = distanceAt(tap);
        // A ray in the camera basis varies linearly with pixel offset.
        // Difference the depths first to retain precision on flat ground.
        float dz = z-center.z;
        float3 d = float3(center.xy*dz + float2(delta)*pixelScale*z,dz);
        float d2 = dot(d,d);
        // Evaluate both horizons without divergent early exits. The radial
        // fade is exactly zero outside the sphere. Reject clamped taps.
        float cosine = clamp(dot(d,v)*rsqrt(max(d2,1e-10))-.012,-1.0,1.0);
        float fade = 1 - smoothstep(.08,1.0,d2/(radius*radius));
        if (all(tap == sampleAt) && d2 >= 1e-10 && dot(normal,d) >= .0004)
            horizon[side] = max(horizon[side],lerp(flat[side],cosine,fade));
    }
}

void integrateSlice(int2 at, float3 center, float2 pixelScale, float3 normal, float3 v,
                    float pixels, float radius, float jitter, float2 axis, int slice, int steps,
                    inout float sum, inout float unoccluded) {
    float3 t = float3(axis,0);
    t = normalize(t - dot(v,t)*v);
    float2 projected = float2(max(.001,dot(normal,v)),dot(normal,t));
    float magnitude = length(projected);
    projected /= magnitude;
    float gamma = atan2(projected.y, projected.x);
    float2 flat = float2(projected.y, -projected.y);
    float2 horizon = flat;
    int phase = (at.x ^ at.y ^ slice) & 1;
    if (steps == 6) {
        [ForceUnroll] for (int pair = 0; pair < 4; ++pair) {
            int step = pair < 3 ? pair : 4;
            sampleHorizon(at,center,pixelScale,normal,v,axis,pixels,radius,jitter,step,6,phase,flat,horizon);
        }
    } else {
        [loop] for (int step = 0; step < 8; ++step) {
            sampleHorizon(at,center,pixelScale,normal,v,axis,pixels,radius,jitter,step,8,phase,flat,horizon);
        }
    }
    // cos(2*theta-gamma) from the horizon cosines already in registers.
    // At the tangent limits the unoccluded integral is x + gamma*y.
    float2 extent = acos(clamp(horizon,-1,1));
    float2 sine = sqrt(max(0,1-horizon*horizon));
    float aligned = (2-dot(horizon,horizon))*projected.x;
    float tilted = extent.y-extent.x + horizon.x*sine.x-horizon.y*sine.y;
    sum += .5*magnitude*(aligned+tilted*projected.y);
    unoccluded += magnitude*(projected.x+gamma*projected.y);
}

float groundTruthAO(int2 at, float depth, float3 normal) {
    float2 xy = (float2(at)+.5-jitterPixels())*(2./float2(imageSize()))-1;
    float2 scale = 1./float2(camera.scaleX,camera.scaleY);
    float2 pixelScale = (2./float2(imageSize()))*scale;
    float3 center = float3(xy*scale,depth);
    normal = float3(dot(normal,camera.right),-dot(normal,camera.up),dot(normal,camera.forward));
    float3 v = normalize(-float3(center.xy,1));
    float radius = enabled(1) ? .48 : .95;
    float pixels = .5 * imageSize().y * camera.scaleY * radius / depth;
    if (pixels < 1.5) return 1;
    // Nearby particle crests can project a horizon hundreds of pixels
    // away. Share the rotation and radial phase within a small tile so
    // the depth reads stay local. Keep every receiver, tap, tangent test
    // and alternating outer stratum independent at native resolution.
    int2 tile = terrainEnabled(1048576) ? int2(8,4) : terrainEnabled(2048) ? int2(4,2) : int2(2,1);
    int2 seed = imageSize().y >= 1080 ? at / tile : at;
    float angle = pi * frac(52.982 * frac(dot(float2(seed),float2(.06711056,.00583715))));
    float jitter = frac(dot(float2(seed),float2(.75487767,.56984029)));
    float sum = 0, unoccluded = 0;
    float2 first = float2(cos(angle),sin(angle));
    // At native 1080p keep both close samples on both sides of each
    // slice. Stagger the four outer radial strata between opposite
    // horizons, complementing the neighbouring pixel's pattern. This
    // evaluates 16 taps per pixel, without upsampling or temporal state.
    if (imageSize().y >= 1080) {
        // Expose both independent sets of depth taps to the scheduler.
        [ForceUnroll] for (int slice = 0; slice < 2; ++slice)
            integrateSlice(at,center,pixelScale,normal,v,pixels,radius,jitter,
                           slice == 0 ? first : float2(-first.y,first.x),slice,6,sum,unoccluded);
    } else {
        [loop] for (int slice = 0; slice < 5; ++slice) {
            float phi = angle + slice * pi/5;
            integrateSlice(at,center,pixelScale,normal,v,pixels,radius,jitter,
                           float2(cos(phi),sin(phi)),slice,8,sum,unoccluded);
        }
    }
    return saturate(sum / max(.001, unoccluded));
}

[[vk::binding(18,0)]] Texture2D<float4> indirectBuffer;

// A visibility sample can also contribute to the eight neighbours of
// the receiver. Keep this one-pixel halo around every indirect surface.
bool needsVisibility(int2 at) {
    if (!terrainEnabled(1048576) || enabled(64) || any(indirectBuffer[at].rgb != 0)) return true;
    float3 energy = 0;
    [unroll] for (int j=-1; j<=1; ++j) {
        [unroll] for (int i=-1; i<=1; ++i) {
            if (i!=0 || j!=0) {
                int2 tap = clamp(at+int2(i,j),0,int2(imageSize())-1);
                energy = max(energy,abs(indirectBuffer[tap].rgb));
            }
        }
    }
    return any(energy!=0);
}

[shader("compute")]
[numthreads(16,8,1)]
void gtaoMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= imageSize())) return;
    // Spend the unused three UNORM8 channels on the exact three
    // resolved normal bytes, including for partly covered neighbours.
    float3 encoded = geometryBuffer[at].xyz;
    float value = 1;
    if (enabled(2) && depthBuffer[at] < 1 && directBuffer[at].a > .999 && needsVisibility(int2(at))) {
        float3 normal = normalize(encoded*2 - 1);
        value = groundTruthAO(int2(at),distanceAt(int2(at)),normal);
    }
    rawVisibility[at] = float4(value,encoded);
}

float bilateralVisibility(int2 at) {
    if (!enabled(2) || depthBuffer[at] >= 1 || directBuffer[at].a < .999) return 1;
    float z = distanceAt(at);
    // gtaoMain preserved the resolved normal in the same footprint.
    // Avoid another full-resolution geometry fetch in the composite.
    float4 centre = visibility[at];
    float3 n = normalize(centre.gba*2-1);
    float result = 0, weights = 0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 q = clamp(at+int2(i,j), int2(0), int2(imageSize())-1);
            float4 tap = i==0 && j==0 ? centre : visibility[q];
            float agreement = saturate(dot(tap.gba*2-1,n));
            float w = exp2(-.65*(i*i+j*j) - 48*abs(distanceAt(q)-z)/z) * agreement*agreement;
            result += w * tap.r;
            weights += w;
        }
    }
    return result / max(.001,weights);
}
