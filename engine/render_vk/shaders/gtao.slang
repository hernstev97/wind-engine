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
void sampleHorizon(int2 at, float3 position, float3 normal, float3 v, float2 axis,
                   float pixels, float radius, float jitter, int step, int steps, int phase,
                   float2 flat, inout float2 horizon) {
    bool stagger = steps == 6 && step >= 2;
    [ForceUnroll] for (int side = 0; side < 2; ++side) {
        int stratum = step + (stagger ? (side ^ phase) : 0);
        float u = (stratum + jitter) / steps;
        float2 offset = axis * (1.5 + u*u * pixels);
        int2 sampleAt = at + int2(round(side == 0 ? -offset : offset));
        int2 tap = clamp(sampleAt,0,int2(imageSize())-1);
        float z = distanceAt(tap);
        float3 d = rayAt(tap)*z - position;
        float d2 = dot(d,d);
        // Evaluate both horizons without divergent early exits. The radial
        // fade is exactly zero outside the sphere. Reject clamped taps.
        float cosine = clamp(dot(d,v)*rsqrt(max(d2,1e-10))-.012,-1.0,1.0);
        float fade = 1 - smoothstep(.08,1.0,d2/(radius*radius));
        if (all(tap == sampleAt) && d2 >= 1e-10 && dot(normal,d) >= .0004)
            horizon[side] = max(horizon[side],lerp(flat[side],cosine,fade));
    }
}

float groundTruthAO(int2 at, float depth, float3 normal) {
    float3 position = rayAt(at) * depth;
    float3 v = normalize(-position);
    float radius = enabled(1) ? .48 : .95;
    float pixels = .5 * imageSize().y * camera.scaleY * radius / depth;
    if (pixels < 1.5) return 1;
    // Nearby particle crests can project a horizon hundreds of pixels
    // away. Share the rotation and radial phase within a small tile so
    // the depth reads stay local. Keep every receiver, tap, tangent test
    // and alternating outer stratum independent at native resolution.
    int2 seed = terrainEnabled(2048) && imageSize().y >= 1080 ? at / int2(4,2) : at;
    float angle = pi * frac(52.982 * frac(dot(float2(seed),float2(.06711056,.00583715))));
    float jitter = frac(dot(float2(seed),float2(.75487767,.56984029)));
    float sum = 0, unoccluded = 0;
    // At native 1080p keep both close samples on both sides of each
    // slice. Stagger the four outer radial strata between opposite
    // horizons, complementing the neighbouring pixel's pattern. This
    // evaluates 16 taps per pixel, without upsampling or temporal state.
    int slices = imageSize().y >= 1080 ? 2 : 5;
    int steps = imageSize().y >= 1080 ? 6 : 8;
    [loop] for (int slice = 0; slice < slices; ++slice) {
        float phi = angle + slice * pi/slices;
        float2 axis = float2(cos(phi), sin(phi));
        float3 t = axis.x*camera.right - axis.y*camera.up;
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
                sampleHorizon(at,position,normal,v,axis,pixels,radius,jitter,step,6,phase,flat,horizon);
            }
        } else {
            [loop] for (int step = 0; step < 8; ++step) {
                sampleHorizon(at,position,normal,v,axis,pixels,radius,jitter,step,8,phase,flat,horizon);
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
    return saturate(sum / max(.001, unoccluded));
}

[shader("compute")]
[numthreads(16,8,1)]
void gtaoMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= imageSize())) return;
    float value = 1;
    if (enabled(2) && depthBuffer[at] < 1 && directBuffer[at].a > .999) {
        float3 normal = normalize(geometryBuffer[at].xyz*2 - 1);
        value = groundTruthAO(int2(at),distanceAt(int2(at)),normal);
    }
    rawVisibility[at] = float4(value,0,0,1);
}

float bilateralVisibility(int2 at, float3 n) {
    if (!enabled(2) || depthBuffer[at] >= 1 || directBuffer[at].a < .999) return 1;
    float z = distanceAt(at);
    float result = 0, weights = 0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 q = clamp(at+int2(i,j), int2(0), int2(imageSize())-1);
            float agreement = saturate(dot(geometryBuffer[q].xyz*2-1,n));
            float w = exp2(-.65*(i*i+j*j) - 48*abs(distanceAt(q)-z)/z) * agreement*agreement;
            result += w * visibility[q].r;
            weights += w;
        }
    }
    return result / max(.001,weights);
}
