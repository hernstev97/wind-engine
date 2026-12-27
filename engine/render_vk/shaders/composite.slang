#include "view.slang"
#include "sky_hillaire.slang"
#include "gtao.slang"
#include "tonemap_agx.slang"

[[vk::binding(18,0)]] Texture2D<float4> indirectBuffer;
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
[numthreads(8,8,1)]
void composeMain(uint2 at : SV_DispatchThreadID) {
    if (any(at >= dimensions)) return;
    float4 direct = directBuffer[at];
    float4 aux = geometryBuffer[at];
    float coverage = direct.a;
    float ao = bilateralVisibility(int2(at), normalize(aux.xyz * 2 - 1));
    float4 surface = shadingNormals[at];
    float3 n = normalize(surface.xyz*2 - 1);
    float4 base = baseColors[at];
    float3 albedo = select(base.rgb < .04045, base.rgb / 12.92, pow((base.rgb+.055)/1.055, 2.4));
    float4 indirect = indirectBuffer[at];
    // The lower hemisphere is already lit by the ground that occludes the sky.
    // Multiply the remaining visibility by high-frequency material cavities.
    float visibility = surface.a * lerp(ao, 1, .5*(1-n.z));
    float3 diffuse = diffuseVisibility(visibility, albedo);
    float nv = saturate(dot(n,normalize(-rayAt(int2(at)))));
    float glossy = saturate(pow(nv + visibility, exp2(-16*base.a-1)) - 1 + visibility);
    float3 hdr = direct.rgb + indirect.rgb * lerp(diffuse, float3(glossy), indirect.a);
    if (coverage < 1) hdr += (1-coverage) * atmosphere(normalize(rayAt(int2(at))));
    float3 light = coverage * (sunlight[9].rgb * saturate(dot(n,camera.towardLight)) * aux.a
                 + skyIrradiance(n) * diffuse);
    debugLighting[at] = float4(srgb(light/12),ao);
    sceneRadiance[at] = float4(hdr,coverage);
    float3 displayed = enabled(16) ? agx(hdr) : srgb(hdr);
    finalColor[at] = float4(displayed,1);
}
