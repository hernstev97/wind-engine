#include "shadow_pcf.slang"

[[vk::binding(47,0)]] StructuredBuffer<uint> probes;
[[vk::binding(48,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> bounceOut;
[[vk::binding(49,0)]] Texture2D<float4> bounceIn;

[[vk::binding(42,0)]] Texture2D<uint> giIds;

// Water packs optical diagnostics into the albedo plane. It contributes
// radiance to nearby receivers but has no second Lambertian interface.
bool diffuseReceiver(int2 q) {
    uint id = giIds[q];
    uint kind = id & 0x600000ffu;
    return id!=0 && kind!=2 && kind!=0x82 && id!=8 && id!=9 && id!=10;
}

int spacing() { return imageSize().y>=1080 ? 6 : 3; }

// Probe RGB stores diffuse reflectance, not view-dependent outgoing light.
// Evaluate illumination against the current solar depth map even off screen.
float3 probeLight(uint cell, float3 p, float pitch, float3 dir) {
    float3 n = normalize(float3((cell >> uint3(0,5,10)) & 31u)-15.5);
    if (dot(n,dir) >= 0) return 0;
    float3 root = float3((cell >> uint3(15,20,25)) & 31u)/31;
    float3 q = lightPoint(p + n*(pitch*.55));
    float lit = camera.shadows != 0 && all(abs(q.xy)<1) ?
        shadowMap.SampleCmpLevelZero(shadowSampler,q.xy*.5+.5,q.z) : 1;
    return root*root*(.96/pi)*(sunlight[9].rgb*(lit*saturate(dot(n,camera.towardLight)))
                               + skyIrradiance(n));
}

// Trace the first occupied cell, then refine at full screen resolution.
// Never fetch a farther sender through a backface. A screen sample must
// agree with the surface in world position, orientation and coverage.
float3 incoming(float3 p, float3 d, float pitch, out bool blocked) {
    float3 origin = p/pitch + float3(64,64,32);
    // March the near field in screen space before consulting the coarse
    // surface grid. These samples include moving objects, grass and foam.
    float3 v0 = p-camera.eye;
    float3 start = float3(dot(v0,camera.right),dot(v0,camera.up),dot(v0,camera.forward));
    float3 delta = pitch*float3(dot(d,camera.right),dot(d,camera.up),dot(d,camera.forward));
    blocked = false;
    [unroll] for (int j=1; j<=3; ++j) {
        float3 v = start + delta*(.5*j);
        float2 uv = .5+.5*float2(camera.scaleX,-camera.scaleY)*v.xy/max(v.z,.001);
        int2 q = int2(uv*float2(imageSize())+jitterPixels());
        if (v.z>camera.nearClip && all(q>=0) && all(q<int2(imageSize()))) {
            float gap = v.z-distanceAt(q);
            if (gap>=0 && gap<.45*pitch && dot(geometryBuffer[q].xyz*2-1,d)<-.15) {
                blocked = true;
                return min(directBuffer[q].rgb+indirectBuffer[q].rgb,sunlight[9].rgb/pi);
            }
        }
    }
    [loop] for (int step=1; step<=24; ++step) {
        float3 u = origin + d*(step*.85);
        int3 c = int3(floor(u));
        if (any(c<0) || any(c>=int3(128,128,64))) break;
        uint cell = probes[c.x + 128*(c.y + 128*c.z)];
        if (cell == 0) continue;
        blocked = true;
        float3 point = (float3(c)+.5-float3(64,64,32))*pitch;
        float3 fallback = probeLight(cell,point,pitch,d);
        float3 v = point-camera.eye;
        float z = dot(v,camera.forward);
        float2 uv = .5+.5*float2(dot(v,camera.right)*camera.scaleX,
                                 -dot(v,camera.up)*camera.scaleY)/max(z,.001);
        int2 q = int2(uv*float2(imageSize())+jitterPixels());
        if (z < camera.nearClip || any(q<0) || any(q>=int2(imageSize()))) return fallback;
        float error = abs(distanceAt(q)-z)/pitch;
        float3 normal = geometryBuffer[q].xyz*2-1;
        float4 direct = directBuffer[q];
        float confidence = (1-smoothstep(.35,1,error))*smoothstep(0,.35,-dot(normal,d));
        confidence *= saturate(16*min(min(uv.x,uv.y),min(1-uv.x,1-uv.y)));
        // Suppress unresolved specular glints, never feed last frame's GI back.
        float3 reflected = min(max(direct.rgb,0),sunlight[9].rgb/pi);
        // Include the illuminated neighbour's diffuse sky response too.
        // This G-buffer predates GI composition and cannot contain feedback.
        reflected += min(max(indirectBuffer[q].rgb,0),sunlight[0].rgb/pi);
        return lerp(fallback, reflected, direct.a>.999 ? confidence : 0);
    }
    // The scan's finite plane extends beyond the local probe volume.
    if (enabled(1) && d.z<0 && p.z>0 && -p.z/d.z>20*pitch) return sunlight[10].rgb;
    return 0;
}

[shader("compute")]
[numthreads(8,8,1)]
void giMain(uint2 at : SV_DispatchThreadID) {
    uint stride = uint(spacing());
    if (any(at*stride>=imageSize())) return;
    int2 q = int2(min(at*stride+stride/2,imageSize()-1));
    float z = distanceAt(q);
    float4 geom = geometryBuffer[q];
    float3 n = normalize(geom.xyz*2-1);
    float pitch = enabled(1) ? .05 : terrainEnabled(1048576) ? .125 : .5;
    float3 p = camera.eye + z*rayAt(q) + n*(1.12*pitch);
    if (!diffuseReceiver(q) || all(indirectBuffer[q].rgb==0) ||
        any(abs(p/pitch)>=float3(64,64,32))) {
        bounceOut[at] = float4(0,0,0,-1);
        return;
    }
    // Cosine-weighted disk strata. Phase is spatial only. TAA reprojects
    // the filtered linear sum and rejects stale surfaces at disocclusions.
    float3 t = normalize(cross(abs(n.z)<.95 ? float3(0,0,1) : float3(1,0,0),n));
    float3 b = cross(n,t);
    // A linear screen-space phase forms visible long beats after
    // reconstruction. Scramble both coordinates before rotating the disk.
    uint state = (at.x+at.y*65537u)*747796405u+2891336453u;
    uint word = ((state >> ((state >> 28u)+4u)) ^ state)*277803737u;
    float phase = float((word >> 22u)^word) * (1.0/4294967296.0);
    float3 light = 0;
    float open = 0, upper = 0;
    int count = stride==6 ? 8 : 32;
    [loop] for (int i=0; i<count; ++i) {
        float u = (i+.5)/count;
        float s,c;
        sincos(2*pi*phase+i*2.39996323,s,c);
        float3 d = sqrt(1-u)*n+sqrt(u)*(c*t+s*b);
        bool hit;
        light += incoming(p,d,pitch,hit);
        upper += d.z>0 ? 1 : 0;
        open += d.z>0 && !hit ? 1 : 0;
    }
    bounceOut[at] = float4(light/count, open/max(1,upper));
}

// Cross bilateral reconstruction. A missing footprint leaves the original
// sky model intact. The query result is independent of the tracing backend.
float4 diffuseBounce(int2 at, float3 n) {
    int stride = spacing();
    int2 last = (int2(imageSize())-1)/stride;
    float z = distanceAt(at);
    float4 sum = 0;
    float total = 0;
    float4 edge = 0;
    float edgeWeight = 0;
    // A five-tap diameter covers the same projected area at the
    // denser trace rate. Filter irradiance before applying material detail.
    int radius = stride==3 ? 2 : 1;
    [loop] for (int j=-radius;j<=radius;++j) {
        [loop] for (int i=-radius;i<=radius;++i) {
            int2 pos = clamp(at/stride+int2(i,j),0,last);
            int2 q = min(pos*stride+stride/2,int2(imageSize())-1);
            float4 sample = bounceIn[pos];
            float normal = saturate(dot(n,geometryBuffer[q].xyz*2-1));
            float2 offset = float2(q-at);
            float dz = abs(distanceAt(q)-z)/z;
            float width = stride==3 ? .23 : .765;
            float weight = exp2(-width*dot(offset,offset)/(stride*stride)-90*dz);
            // At a multisample silhouette the resolved normal is an average
            // of two faces. Keep a second estimate using only samples of
            // the same object on the same side of the depth discontinuity.
            if (stride==3 && sample.a>=0 && dz<.055 && giIds[q]==giIds[at]) {
                edge += weight*sample;
                edgeWeight += weight;
            }
            weight *= normal*normal;
            if (sample.a<0 || normal<.65) weight = 0;
            sum += weight*sample;
            total += weight;
        }
    }
    if (total>.001) return sum/total;
    if (edgeWeight>0) return edge/edgeWeight;
    return float4(0,0,0,-1);
}

[[vk::binding(50,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> filteredGI;
[[vk::binding(51,0)]] Texture2D<float4> giLight;

[shader("compute")]
[numthreads(16,8,1)]
void giResolve(uint2 at : SV_DispatchThreadID) {
    if (any(at>=imageSize())) return;
    float4 result = float4(0,0,0,-1);
    if (diffuseReceiver(int2(at)) && any(indirectBuffer[at].rgb!=0))
        result = diffuseBounce(int2(at),normalize(geometryBuffer[at].xyz*2-1));
    filteredGI[at] = result;
}
