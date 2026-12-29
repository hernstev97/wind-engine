#include "view.slang"
#include "sky_hillaire.slang"
#include "shadow_pcf.slang"
#include "scattering.slang"

[[vk::binding(56,0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> integrated;

// Cumulative in-scatter and transmittance at logarithmic slice boundaries.
// The entire frustum is integrated independently of surface silhouettes.
// Only the final lookup uses opaque/water depth, never a neighbour's depth.
[shader("compute")]
[numthreads(8,8,1)]
void fogMain(uint2 at : SV_DispatchThreadID) {
    uint w,h,layers;
    integrated.GetDimensions(w,h,layers);
    if (any(at>=uint2(w,h))) return;
    float2 ndc = 2*(float2(at)+.5)/float2(w,h)-1;
    float3 ray = camera.forward + (ndc.x/camera.scaleX)*camera.right
                                - (ndc.y/camera.scaleY)*camera.up;
    float rayLength = length(ray);
    float mu = dot(ray/rayLength,camera.towardLight);
    float3 sun = sunlight[9].rgb;
    float3 ambient = enabled(4) ? max(0,sunlight[0].rgb*(.282095/pi)) : 0;
    float3 blue = ambient*float3(.46,.79,1.27)+sun*betaR*(3*(1+mu*mu)/(16*pi))*8.5;
    float3 mie = sun*phaseHG(mu,.59);
    float transmission = 1;
    float3 inscatter = 0;
    float last = 0;
    integrated[uint3(at,0)] = float4(0,0,0,1);
    float stride = log2(1+camera.farClip)/(layers-1);
    [loop] for (uint z=1;z<layers;++z) {
        float end = exp2(z*stride)-1;
        float mid = (last+end)*.5;
        float3 p = camera.eye+ray*mid;
        float ds = (end-last)*rayLength;
        float low = exp2(-max(p.z,0)*.20);
        // The lowest layer is denser above moving water. Limit the
        // extinction within arm's reach independently of world position.
        float mist = low*(.003*exp2(-mid*.045) +
                          (terrainEnabled(1024) ? .026*exp2(-mid*.20) : 0));
        float aerial = .00046*exp2(-max(p.z,0)*.0015);
        float extinction = (mist+aerial)*smoothstep(3.9,6.8,mid*rayLength);
        float visibility = 1;
        if (terrainEnabled(1u<<28) && mid<64) {
            // Fixed quadrature through the shadow atlas resolves narrow
            // gaps between overhangs inside a logarithmic depth interval.
            float3 step = ray*((end-last)*.125);
            visibility = mid<24 ? .25*(coarseVisibility(p-3*step)+coarseVisibility(p-step)
                                      +coarseVisibility(p+step)+coarseVisibility(p+3*step))
                                : coarseVisibility(p);
        }
        float light = visibility*cloudSun(p);
        float3 source = lerp(blue + .09*mie*light, ambient*.24 + mie*1.35*light,
                             mist/max(1e-8,mist+aerial));
        float absorb = 1-exp(-extinction*ds);
        inscatter += transmission*absorb*source;
        transmission *= 1-absorb;
        integrated[uint3(at,z)] = float4(inscatter,transmission);
        last = end;
    }
}
