#include "view.slang"

// Instance-local vertex data are shared by all three passes and all placements.
struct Placement {
    float3 center; float radius;
    float2 spin; float scale; uint layer;
};
[[vk::binding(0,1)]] StructuredBuffer<Placement> rocks;

float3 rotateRock(Placement p, float3 v) {
    return float3(p.spin.x*v.x-p.spin.y*v.y, p.spin.y*v.x+p.spin.x*v.y, v.z);
}

// Diameter in pixels, independent of resolution, FOV and asset scale.
// The adjacent levels share one complementary coverage test at both boundaries.
float lodCoordinate(Placement p) {
    float z = max(camera.nearClip, dot(p.center-camera.eye,camera.forward));
    float pixels = p.radius * camera.scaleY * imageSize().y / z;
    return 2 - smoothstep(122.,178.,pixels) - smoothstep(310.,420.,pixels);
}
