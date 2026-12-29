#include "view.slang"
#include "sky_hillaire.slang"
#include "gtao.slang"
#include "scattering.slang"
#include "gi.slang"
#include "tonemap_agx.slang"

[[vk::binding(19,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> finalColor;
[[vk::binding(20,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> debugLighting;
[[vk::binding(21,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> sceneRadiance;
[[vk::binding(22,0)]] Texture2D<float4> shadingNormals;
[[vk::binding(23,0)]] Texture2D<float4> baseColors;
[[vk::binding(65,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> visibleIds;

[[vk::binding(52,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> contactOut;
[[vk::binding(53,0)]] Texture2D<float4> contactIn;

[[vk::binding(57,0)]] Texture3D<float4> integrated;
[[vk::binding(58,0)]] SamplerState postSampler;

// Trace toward the sun in camera space. A foreground depth discontinuity
// is not a hit unless the sampled surface actually lies inside the slab.
float contactVisibility(int2 at) {
    float z = distanceAt(at);
    float4 surface = geometryBuffer[at];
    if (z > 12 || surface.a < .01 || !diffuseReceiver(at) || directBuffer[at].a < .999)
        return 1;
    float3 n = surface.xyz*2-1;
    float3 l = camera.towardLight;
    if (dot(n,l) <= 0 || dot(n,n) < .8) return 1;
    float3 ray = rayAt(at);
    float pixel = 2*z/(camera.scaleY*imageSize().y);
    float limit = clamp(pixel*9,.022,.085);
    float thickness = clamp(3*pixel,.006,.023);
    float3 d = float3(dot(l,camera.right),-dot(l,camera.up),dot(l,camera.forward));
    float2 xy = float2(dot(ray,camera.right),-dot(ray,camera.up));
    float2 delta = (d.xy-xy*d.z)*float2(camera.scaleX,camera.scaleY)*.5*imageSize();
    float hit = 0;
    [unroll] for (int i=1; i<=8; ++i) {
        float t = limit*i/8;
        float expected = z+d.z*t;
        int2 q = at+int2(round(delta*t/expected));
        if (all(q>=0) && all(q<int2(imageSize())) && any(q!=at)) {
            float sampleZ = distanceAt(q);
            float gap = expected-sampleZ;
            float height = dot(n,rayAt(q)*sampleZ-ray*z);
            if (gap > .0006 && gap < thickness && height > max(.0007,pixel*.65)
                && diffuseReceiver(q))
                hit = max(hit,smoothstep(.0006,.002,gap)*(1-smoothstep(.55,1,gap/thickness))
                              *(1-smoothstep(.45,1,t/limit)));
        }
    }
    return 1-.72*hit*(1-smoothstep(8,12,z));
}

[shader("compute")]
[numthreads(16,8,1)]
void contactMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= imageSize())) return;
    contactOut[at] = float4(0,0,0,contactVisibility(int2(at)));
}

float3 diffuseVisibility(float visibility, float3 albedo) {
    // Jimenez et al., GTAO multi-bounce fit. Bright diffuse surfaces return
    // part of the obscured energy to the local environment.
    float3 a = 2.0404 * albedo - .3324;
    float3 b = -4.7951 * albedo + .6417;
    float3 c = 2.7552 * albedo + .6903;
    return saturate(max(visibility, ((visibility*a + b)*visibility + c)*visibility));
}

float4 volumeAt(uint2 at, float z) {
    float2 uv = (float2(at)+.5-jitterPixels())/float2(imageSize());
    float slice = saturate(log2(1+z)/log2(1+camera.farClip));
    uint w,h,layers;
    integrated.GetDimensions(w,h,layers);
    return integrated.SampleLevel(postSampler,float3(uv,(.5+slice*(layers-1))/layers),0);
}

[shader("compute")]
[numthreads(16,8,1)]
void composeMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= imageSize())) return;
    // Each invocation reads its own temporary values before overwriting
    // either output. Do not mix the receiver's sky or fog into the spray.
    float nearZ = nearHeight(at);
    float eyeZ = immersion[0].y;
    bool wet = nearZ < 0;
    float4 spray = 0;
    if (terrainEnabled(1u<<27)) {
        spray = sceneRadiance[at];
        if (spray.a>0 && !wet && terrainEnabled(1u<<21)) {
            uint4 bytes = uint4(round(debugLighting[at]*255));
            float z = asfloat(bytes.x|(bytes.y<<8)|(bytes.z<<16)|(bytes.w<<24));
            float4 air = volumeAt(at,z);
            spray.rgb = spray.rgb*air.a+spray.a*air.rgb;
        }
    }
    float4 direct = directBuffer[at];
    float coverage = direct.a;
    // With no indirect radiance the entire visibility term vanishes.
    // Diagnostic output still needs the actual filtered AO and lighting.
    float4 indirect = indirectBuffer[at];
    float contact = (camera.shadows & 4u) != 0 ? contactIn[at].a : 1;
    float3 hdr = direct.rgb * contact;
    if (any(indirect.rgb != 0) || enabled(64)) {
        // GTAO and GI share the resolved geometry normal.
        float ao = bilateralVisibility(int2(at));
        float4 surface = shadingNormals[at];
        float3 n = normalize(surface.xyz*2 - 1);
        float4 base = baseColors[at];
        float3 albedo = select(base.rgb < .04045, base.rgb / 12.92, pow((base.rgb+.055)/1.055, 2.4));
        // The lower hemisphere is already lit by the ground that occludes the sky.
        // Multiply the remaining visibility by high-frequency material cavities.
        float visibility = surface.a * lerp(ao, 1, .5*(1-n.z));
        float3 diffuse = diffuseVisibility(visibility, albedo);
        // The metal channel is exactly zero on the water and scanned
        // stone. Only mixed or metallic surfaces need the glossy term.
        if (indirect.a != 0) {
            float nv = saturate(dot(n,normalize(-rayAt(int2(at)))));
            float glossy = saturate(pow(nv + visibility, exp2(-16*base.a-1)) - 1 + visibility);
            diffuse = lerp(diffuse, float3(glossy), indirect.a);
        }
        float3 bounce = 0;
        if (enabled(32768) && coverage>.999 && depthBuffer[at]<1 && indirect.a<1 &&
            any(indirect.rgb!=0)) {
            float4 incomingLight = giLight[at];
            if (incomingLight.a>=0) {
                // Replace the uniform lower hemisphere. GTAO and the traced
                // sky fraction overlap, so use the more restrictive estimate.
                // Neither visibility term multiplies a confirmed diffuse hit.
                float3 rho = saturate(albedo)*(.96*(1-indirect.a));
                float3 lower = enabled(4) ? sunlight[10].rgb*(.5*(1-n.z)) : 0;
                indirect.rgb = max(0,indirect.rgb-rho*lower);
                diffuse = min(diffuse,float3(incomingLight.a));
                if (terrainEnabled(1048576) && (visibleIds[at]&0x600000ffu)==6) {
                    // The river G-buffer includes directional wet darkening
                    // and a second film factor. Recover the substrate for
                    // diffuse incidence. At a water/air interface 1/IOR^2
                    // escapes, the remainder scatters again in the stone.
                    float film = float((visibleIds[at]>>8)&255u)/255;
                    float3 dry = saturate(albedo/(lerp(.87,.41,film)*(1-.64*film)));
                    float escape = 1/(1.333*1.333);
                    float3 coated = dry*escape/(1-dry*(1-escape));
                    rho = .96*lerp(albedo,coated,film);
                }
                bounce = rho*incomingLight.rgb;
            }
        }
        hdr += indirect.rgb * diffuse + bounce;
        if (enabled(64)) {
            float cloud = cloudSun(camera.eye + rayAt(int2(at))*distanceAt(int2(at)));
            float3 light = coverage * (sunlight[9].rgb * saturate(dot(n,camera.towardLight))
                         * geometryBuffer[at].a * contact * cloud
                         + skyIrradiance(n) * diffuse + pi*bounce);
            debugLighting[at] = float4(srgb(light/12),ao);
        }
    }
    float3 ray = rayAt(int2(at));
    if (!wet && terrainEnabled(1u<<21) && coverage > 0) {
        float4 air = volumeAt(at,distanceAt(int2(at)));
        hdr = hdr*air.a+coverage*air.rgb;
    }
    float3 sky = 0;
    if (wet) {
        sky = waterScatter();
    } else if (terrainEnabled(1) && enabled(4) && !terrainEnabled(1u<<26)) {
        // The finite patch ends before the geometric horizon. Fade its outer
        // apron into horizon radiance from the same sky LUT, in linear light.
        float2 p = camera.eye.xy + ray.xy * distanceAt(int2(at));
        float haze = smoothstep(18, 32, max(abs(p.x), abs(p.y)));
        if (haze > 0 || coverage < 1) {
            float3 direction = normalize(ray);
            float3 air = lerp(upperSky(float3(ray.xy,0)), sunlight[10].rgb,
                              .55 * smoothstep(0, .35, -direction.z));
            hdr = lerp(hdr, coverage * air, haze);
            if (coverage < 1) sky = ray.z > 0 ? atmosphere(direction) : air;
        }
    } else if (coverage < 1) sky = atmosphere(normalize(ray));
    if (coverage < 1) {
        // Hillaire already represents the long path to space. Only pass
        // uncovered rays through the immediate, shadowed aerosol layer.
        if (!wet && terrainEnabled(1u<<21)) {
            float4 localAir = volumeAt(at,6.2/length(ray));
            sky = sky*localAir.a+localAir.rgb;
        }
        hdr += (1-coverage)*sky;
    }
    if (wet || eyeZ<0) {
        // If the interface clipped against the near plane, integrate just
        // the submerged interval. D32 is forward depth, not ray distance.
        float z = wet ? distanceAt(int2(at)) : 0;
        if (wet != (eyeZ<0)) {
            float crossing = camera.nearClip*eyeZ/(eyeZ-nearZ);
            z = wet ? z-crossing : crossing;
        }
        hdr = waterPath(hdr,max(0,z)*length(ray));
    }
    // This thread owns the pixel. Publish the transient class only once
    // the receiver's material, wet film, contacts and GI have been applied.
    if (spray.a>0) {
        uint id = 10;
        if (enabled(64)) {
            // Readback needs the receiver's two UNORM masks even through
            // spray. Never reinterpret water optics or a placement as soil.
            uint receiver = visibleIds[at];
            uint kind = receiver & 0x600000ffu;
            if (kind==1 || kind==6) id |= receiver & 0x00ffff00u;
            if (spray.a>=.0007 && spray.a<.05) id |= 1u<<24;
        }
        visibleIds[at] = id;
    }
    hdr = spray.rgb+(1-spray.a)*hdr;
    coverage += (1-coverage)*spray.a;
    bool deferred = enabled(512) || terrainEnabled((1u<<23)|(1u<<24));
    if (enabled(64) || deferred) sceneRadiance[at] = float4(hdr,coverage);
    if (deferred) return; // taaMain or displayMain owns the display transform.
    float3 displayed = enabled(16) ? agx(hdr) : srgb(hdr);
    finalColor[at] = float4(displayed,1);
}
