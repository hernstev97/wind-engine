#include "view.slang"
#include "shadow_pcf.slang"
#include "sky_hillaire.slang"
#include "surface_output.slang"

#include "grass_shape.slang"
[[vk::binding(28,0)]] StructuredBuffer<uint2> visible;

struct Leaf {
    float4 position : SV_Position;
    [[vk::location(0)]] centroid float3 world;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] centroid float2 uv;
    [[vk::location(3)]] nointerpolation float3 tint;
    [[vk::location(4)]] nointerpolation uint id;
    [[vk::location(5)]] nointerpolation float pressed;
};

[shader("vertex")]
Leaf grassVertex(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID) {
    uint count, stride;
    blades.GetDimensions(count, stride);
    Blade blade = animatedBlade(visible[instance + (vertex >= 27 ? count : 0)].x);
    Leaf leaf;
    leaf.world = leafPoint(blade, vertex, camera.eye, leaf.normal, leaf.uv, leaf.tint);
    leaf.id = blade.id;
    leaf.pressed = saturate(blade.depth / blade.height);
    float3 rel = leaf.world - camera.eye;
    float z = dot(rel, camera.forward);
    float depth = camera.farClip * (z-camera.nearClip)/(camera.farClip-camera.nearClip);
    leaf.position = float4(dot(rel,camera.right)*camera.scaleX,
                           -dot(rel,camera.up)*camera.scaleY,depth,z);
    leaf.position.xy += jitterNdc() * z;
    return leaf;
}

[shader("vertex")]
float4 grassShadow(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID) : SV_Position {
    float3 n, tint; float2 uv;
    // A caster must not widen with camera distance. Only the main view
    // needs screen-space LOD compensation for subpixel blades.
    Blade blade = animatedBlade(instance);
    return float4(lightPoint(leafPoint(blade,vertex,blade.anchor,n,uv,tint)), 1);
}

[shader("fragment")]
Output grassPixel(Leaf leaf) {
    float3 v = normalize(camera.eye - leaf.world);
    float3 l = camera.towardLight;
    float3 n = normalize(leaf.normal);
    if (dot(n,v) < 0) n = -n;
    float tip = saturate(leaf.uv.y);
    float crease = 1 - .14*abs(leaf.uv.x);
    float3 base = leaf.tint * lerp(float3(.30,.39,.39),float3(1.53,1.42,1.06),tip) * crease;
    // Turned leaves expose the paler underside. The canopy traps less
    // skylight at its tips than close to the soil.
    base = lerp(base, float3(.243,.199,.067), .77*leaf.pressed);
    float cavity = lerp(.43,1,tip);
    float3 normal = normalize(n + float3(0,0,.62));
    float3 q = lightPoint(leaf.world + .042*l);
    float shadow = camera.shadows != 0 ?
        shadowMap.SampleCmpLevelZero(shadowSampler, q.xy*.5+.5, q.z) : 1;
    float cosine = dot(n,l);
    float3 diffuse = base * (.14 + .86*saturate(dot(normal,l)));
    if (terrainEnabled(16)) {
        // Thin leaf transmission and a forward scattering lobe. Both vanish
        // in shadow and are driven by the same attenuated solar beam.
        float forward = pow(saturate(dot(l,-v)), 5);
        float scatter = .36*saturate(-cosine) + forward*(.23+1.23*tip);
        diffuse += base * float3(1.33,1.08,.43) * scatter;
    }
    float3 direct = diffuse * sunlight[9].rgb * (shadow*cavity/pi);
    float3 indirect = base * skyIrradiance(normal) / pi;
    brushRing(leaf.world, direct, indirect);
    Output o;
    o.direct = float4(direct,1);
    o.id = 0x20000000u | leaf.id;
    o.albedoRoughness = float4(srgb(base),.76);
    o.normals = float4(normal*.5+.5,cavity);
    o.geometry = float4(normalize(n+float3(0,0,.35))*.5+.5,shadow);
    o.indirect = float4(indirect,0);
    return o;
}
