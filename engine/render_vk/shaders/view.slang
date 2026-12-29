#include "srgb.slang"

static const float pi = 3.141592653589793;

struct View {
    float3 eye; float angle;
    float3 right; float scaleX;
    float3 up; float scaleY;
    float3 forward; float nearClip;
    float farClip; uint drawCount; uint shadows; uint features;
    float3 towardLight; float shadowRadius;
    float travel; uint terrainFlags; float mirrorLevel; uint packedSize;
    float2 brushCenter; float brushRadius; uint brushTool;
};
[[vk::push_constant]] ConstantBuffer<View> camera;

uint2 imageSize() { return uint2(camera.packedSize >> 16, camera.packedSize & 0xffff); }

bool enabled(uint flag) { return (camera.features & flag) != 0; }

bool terrainEnabled(uint flag) { return (camera.terrainFlags & flag) != 0; }

// Signed subpixel offsets in units of 1/256 pixel in the upper feature bytes.
float2 jitterPixels() {
    return float2(int(camera.features << 8) >> 24, int(camera.features) >> 24) / 256.0;
}

float2 jitterNdc() { return 2 * jitterPixels() / float2(imageSize()); }

float3 rayAt(int2 pixel) {
    float2 ndc = 2.0 * (float2(pixel) + .5) / float2(imageSize()) - 1 - jitterNdc();
    return camera.forward + (ndc.x / camera.scaleX) * camera.right
                          - (ndc.y / camera.scaleY) * camera.up;
}

#include "immersion.slang"

// The CPU mirrors the camera at the pond datum. Correct it by the current
// displacement (or the full hydraulic head in a multi-level channel).
float3 mirrorEye() {
    float3 eye = camera.eye;
    if (immersion[0].y < 0) eye.z += 2*(immersion[0].x-camera.mirrorLevel);
    return eye;
}

float3 waterExtinction(float sediment) {
    float3 sigma = float3(.93,.442,.316); // inverse metres
    if (terrainEnabled(1048576)) sigma *= float3(1.76,1.58,1.44);
    return terrainEnabled(64) ? sigma + .69314718*sediment : 0;
}
