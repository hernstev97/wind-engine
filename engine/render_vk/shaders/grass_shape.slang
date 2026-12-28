#include "grass_instance.slang"

// Seven strip vertices, two at the buried root, two on each intermediate
// section, one at the pointed end. Repeat endpoints to separate the strips.
float3 leafPoint(Blade b, uint vertex, float3 eye, out float3 normal, out float2 uv, out float3 tint) {
    uint leaf = (vertex+1) / 9;
    uint k = uint(clamp(int((vertex+1) % 9) - 1, 0, 6));
    float t = (k / 2) / 3.0;
    float side = k == 6 ? 0 : (k % 2 == 0 ? -1 : 1);
    uv = float2(side, t);
    uint seed = b.seed + leaf * 0x9e3779b9u;
    seed = (seed ^ (seed >> 16)) * 0x7feb352du;
    seed ^= seed >> 15;
    float4 variation = float4(seed & 255, (seed >> 8) & 255, (seed >> 16) & 255, seed >> 24) / 255.0;
    float yaw = b.yaw + leaf * 2.4 + (variation.x-.5)*1.4;
    float s, c;
    sincos(yaw, s, c);
    float3 across = normalize(cross(b.ground, float3(c,s,0)));
    float3 outwards = cross(across,b.ground);
    float press = saturate(b.depth / b.height);
    float3 axis = normalize(lerp(float3(0,0,1),b.ground,.62));
    // The roots of the shorter tillers spread along the tangent plane.
    // Sink the base into the soil even on slopes. Fade to the three mature
    // shoots before crossing the second list's 20 m culling boundary.
    bool close = leaf >= 3;
    float distance = length(eye-b.anchor);
    float vigor = close ? 1 - smoothstep(13,20,distance) : 1;
    float patch = .5 + .25*sin(dot(b.anchor.xy,float2(1.43,.95)))
                      + .25*sin(dot(b.anchor.xy,float2(-.64,2.38)) + sin(b.anchor.y*4));
    float growth = lerp(.72,1.08,patch);
    float height = b.height * growth * (leaf == 0 ? .87+.37*variation.y :
                                       (close ? .39+.67*variation.y : .69+.42*variation.y));
    float lean = height * (leaf == 0 ? .09+.24*variation.z : .16+.49*variation.z);
    float3 curl = outwards * lean;
    // The primary shoot carries the full elastic displacement in metres.
    float3 bend = float3(b.bend,0) * (leaf == 0 ? 1 : height/b.height);
    float3 lay = float3(b.lay,0);
    lay.z = -dot(lay,b.ground) / b.ground.z;
    float3 sweep = lerp(curl + bend, lay * height, press) * vigor;
    // The elastic offset grows with t². Shorten the vertical projection
    // with its integrated squared slope so a gust also lowers the canopy.
    // Keep the measured horizontal bend unchanged and bound the fold.
    float drop = min(.5*height, (2.0/3)*dot(bend,bend)/height) * (1-press) * vigor;
    float width = (.0041 + .0047*variation.x) * (1 - .70*t*t) * vigor;
    width *= close ? .9 : 1.22 + .76*smoothstep(7,22,distance);
    float3 base = b.anchor;
    if (leaf > 0) {
        base += outwards * (.012 + .082*variation.w) + across*(variation.y-.5)*.084;
    }
    float buried = leaf > 0 ? .024 : .009;
    float3 stem = axis * (height*(1-press)*vigor + buried);
    float3 point = base - buried*b.ground + stem*t + sweep*(t*t);
    point.z -= drop*t*t*t;
    float3 tangent = normalize(stem + 2*t*sweep - float3(0,0,3*drop*t*t));
    float3 edge = normalize(across + (t-.5)*.94*outwards);
    normal = normalize(cross(edge,tangent) + .32*side*edge);
    float gold = saturate(.72*variation.z + .55*patch - .14);
    tint = lerp(float3(.036,.105,.024),float3(.209,.267,.048),gold*gold);
    tint *= .82+.37*variation.y;
    return point + edge * (width*side);
}
