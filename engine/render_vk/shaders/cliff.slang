#include "clusters.slang"
#include "scattering.slang"
#include "shadow_pcf.slang"
#include "sky_hillaire.slang"
#include "pbr_metallic_roughness.slang"
#include "surface_output.slang"

struct Corner {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float2 uv;
    [[vk::location(3)]] float4 tangent;
};

struct Cliff {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 world;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float2 uv;
    [[vk::location(3)]] float4 tangent;
    [[vk::location(4)]] nointerpolation uint tag;
    [[vk::location(5)]] nointerpolation float fade;
    [[vk::location(6)]] nointerpolation uint instance;
};

[shader("vertex")]
float4 cliffShadow(Corner v, uint tag : SV_VulkanInstanceID) : SV_Position {
    Placement p = rocks[tag];
    return float4(lightPoint(p.center + p.scale*rotateRock(p,v.position)),1);
}

[shader("vertex")]
Cliff cliffVertex(Corner v, uint tag : SV_VulkanInstanceID) {
    Placement p = rocks[tag&1023];
    Cliff o;
    o.world = p.center + p.scale*rotateRock(p,v.position);
    o.normal = rotateRock(p,v.normal);
    o.tangent = float4(rotateRock(p,v.tangent.xyz),v.tangent.w);
    o.uv = v.uv;
    o.instance = tag&1023;
    o.tag = (tag & ~1023u) | p.layer;
    o.fade = lodCoordinate(p);
    float3 rel = o.world-(terrainEnabled(1u<<31) ? mirrorEye() : camera.eye);
    if (terrainEnabled(1u<<31) && (camera.brushTool==1 || terrainEnabled(1024))) {
        o.position = hemispherePosition(rel,camera.brushTool==1);
        return o;
    }
    float z = dot(rel,camera.forward);
    o.position = float4(dot(rel,camera.right)*camera.scaleX,-dot(rel,camera.up)*camera.scaleY,
                        camera.farClip*(z-camera.nearClip)/(camera.farClip-camera.nearClip),z);
    o.position.xy += jitterNdc()*z;
    return o;
}

struct Finish {
    uint base; uint cover; float weight; float moisture;
};
[[vk::binding(7,1)]] StructuredBuffer<Finish> finishes;

Output shadeCliff(Cliff input) {
    float3 n = normalize(input.normal);
    float3 v = normalize((terrainEnabled(1u<<31) ? mirrorEye() : camera.eye)-input.world);
    Finish f = finishes[input.tag&1023];
    Material mat = cliffMaterial(input.uv,n,input.tangent,f.base);
    if (f.weight > 0) {
        Material deposits = groundMaterial(input.world,n,int(f.cover));
        float mix = f.weight * smoothstep(.05,.8,n.z+.36*(1-mat.ao));
        mat.base = lerp(mat.base,deposits.base,mix);
        mat.rough = lerp(mat.rough,deposits.rough,mix);
        mat.ao = lerp(mat.ao,deposits.ao,mix);
        mat.normal = normalize(lerp(mat.normal,deposits.normal,mix));
    }
    if (terrainEnabled(4)) {
        float wet = max(1-smoothstep(-.12,.08,input.world.z),f.moisture*(1-mat.ao));
        mat.base *= 1-.56*wet;
        mat.rough = lerp(mat.rough,min(mat.rough,.18),wet);
    }
    float shadow = sunVisibility(input.world,n);
    float3 direct = directBrdf(mat,v,camera.towardLight)*sunlight[9].rgb*
                    shadow*cloudSun(input.world)*smoothstep(-.02,.04,dot(n,camera.towardLight));
    float3 indirect = indirectBrdf(mat,input.world,v);
    Output o;
    o.direct = float4(direct,1);
    o.id = 6;
    o.albedoRoughness = float4(srgb(mat.base),mat.rough);
    o.normals = float4(mat.normal*.5+.5,mat.ao);
    o.geometry = float4(n*.5+.5,shadow);
    o.indirect = float4(indirect,mat.metal);
    return o;
}

[shader("fragment")]
Output cliffPixel(Cliff input) {
    float t = frac(52.982 * frac(dot(floor(input.position.xy),float2(.06711056,.00583715))));
    uint level = (input.tag>>10)&3;
    if (level != uint(input.fade) + uint(frac(input.fade)>t)) discard;
    Output o = shadeCliff(input);
    // Keep the low-byte surface class intact for TAA and GI. Capture
    // separates diagnostic coverage from the public object-ID plane.
    o.id |= (input.instance<<8) | (((level+1) | ((input.tag>>31)<<2)) << 24);
    if (terrainEnabled(1u<<29)) {
        float hue = frac(float((input.tag>>12)&0x7ffff)*.618034);
        float3 tint = .22+.18*cos(6.283*(hue+float3(0,.333,.666)));
        if ((input.tag>>31)!=0) tint = float3(1,.08,.008);
        o.direct = float4(tint*(.4+max(0,dot(input.normal,camera.towardLight))),1);
        o.indirect = 0;
    }
    return o;
}

[shader("fragment")]
float4 cliffMirror(Cliff input) : SV_Target0 {
    bool air = camera.brushTool==1;
    bool submerged = !air && immersion[0].y < 0;
    if (air ? input.world.z<immersion[0].x :
        (submerged ? input.world.z>immersion[0].x : input.world.z<camera.mirrorLevel)) discard;
    Output o = shadeCliff(input);
    float3 shaded = o.direct.rgb+o.indirect.rgb*o.normals.w;
    if (!submerged) return float4(shaded,1);
    float3 delta = mirrorEye()-input.world;
    float column = max(0,immersion[0].x-input.world.z);
    return float4(waterPath(shaded,column/max(.0001,normalize(delta).z)),length(delta));
}
