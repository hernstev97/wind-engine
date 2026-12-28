#include "view.slang"
#include "sky_hillaire.slang"
#include "gtao.slang"
#include "tonemap_agx.slang"

[[vk::binding(19,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> finalColor;
[[vk::binding(20,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> debugLighting;
[[vk::binding(21,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> sceneRadiance;
[[vk::binding(22,0)]] Texture2D<float4> shadingNormals;
[[vk::binding(23,0)]] Texture2D<float4> baseColors;

float3 diffuseVisibility(float visibility, float3 albedo) {
    // Jimenez et al., GTAO multi-bounce fit. Bright diffuse surfaces return
    // part of the obscured energy to the local environment.
    float3 a = 2.0404 * albedo - .3324;
    float3 b = -4.7951 * albedo + .6417;
    float3 c = 2.7552 * albedo + .6903;
    return saturate(max(visibility, ((visibility*a + b)*visibility + c)*visibility));
}

[shader("compute")]
[numthreads(16,8,1)]
void composeMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= imageSize())) return;
    float4 direct = directBuffer[at];
    float coverage = direct.a;
    // With no indirect radiance the entire visibility term vanishes.
    // Diagnostic output still needs the actual filtered AO and lighting.
    float4 indirect = indirectBuffer[at];
    float3 hdr = direct.rgb;
    if (any(indirect.rgb != 0) || enabled(64)) {
        // The geometric normal is resolved for GTAO or diagnostic readback only.
        float4 aux = (enabled(2) || enabled(64)) ? geometryBuffer[at] : float4(.5,.5,1,1);
        float ao = bilateralVisibility(int2(at), normalize(aux.xyz * 2 - 1));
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
        hdr += indirect.rgb * diffuse;
        if (enabled(64)) {
            float3 light = coverage * (sunlight[9].rgb * saturate(dot(n,camera.towardLight)) * aux.a
                         + skyIrradiance(n) * diffuse);
            debugLighting[at] = float4(srgb(light/12),ao);
        }
    }
    float3 ray = rayAt(int2(at));
    if (terrainEnabled(1) && enabled(4)) {
        // The finite patch ends before the geometric horizon. Fade its outer
        // apron into horizon radiance from the same sky LUT, in linear light.
        float2 p = camera.eye.xy + ray.xy * distanceAt(int2(at));
        float haze = smoothstep(18, 32, max(abs(p.x), abs(p.y)));
        if (haze > 0 || coverage < 1) {
            float3 direction = normalize(ray);
            float3 air = lerp(upperSky(float3(ray.xy,0)), sunlight[10].rgb,
                              .55 * smoothstep(0, .35, -direction.z));
            hdr = lerp(hdr, coverage * air, haze);
            if (coverage < 1) hdr += (1-coverage) * (ray.z > 0 ? atmosphere(direction) : air);
        }
    } else if (coverage < 1) hdr += (1-coverage) * atmosphere(normalize(ray));
    if (enabled(64 | 512)) sceneRadiance[at] = float4(hdr,coverage);
    if (enabled(512)) return; // taaMain owns the display transform.
    float3 displayed = enabled(16) ? agx(hdr) : srgb(hdr);
    finalColor[at] = float4(displayed,1);
}
