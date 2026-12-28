#include "grass_shape.slang"

struct Frustum {
    float4 planes[6];
    float3 eye; float rangeSquared;
    uint count; uint blocks; uint vertices; uint lodMask;
    float detailSquared; uint detailVertices; uint capture; uint padding;
};
[[vk::binding(29,0)]] StructuredBuffer<Frustum> frusta;
[[vk::binding(30,0)]] RWStructuredBuffer<uint> runs;
[[vk::binding(28,0)]] RWStructuredBuffer<uint2> compacted;
[[vk::binding(31,0)]] RWStructuredBuffer<uint> indirect;
[[vk::binding(32,0)]] RWStructuredBuffer<float4> tips;

// Keep the exact FP32 operation order of GrassFrustumCuller, including
// grazing roots. dot() and fused multiply-add can change the last bit.
bool inside(Blade b, Frustum f, out bool detail) {
    precise float3 d = b.anchor - f.eye;
    precise float distanceSq = d.x*d.x + d.y*d.y + d.z*d.z;
    detail = distanceSq <= f.detailSquared;
    bool keep = (b.seed & f.lodMask) == 0 && distanceSq <= f.rangeSquared;
    [unroll] for (uint i = 0; i < 6; ++i) {
        float4 p = f.planes[i];
        precise float side = p.x*b.anchor.x + p.y*b.anchor.y + p.z*b.anchor.z + p.w;
        keep = keep && side >= 0;
    }
    return keep;
}

groupshared uint mask[16];

// One bit per root per list. The near list only adds younger leaves,
// never additional primary blades or IDs. Every block owns its two masks.
[shader("compute")]
[numthreads(256,1,1)]
void grassCull(uint index : SV_DispatchThreadID, uint lane : SV_GroupIndex, uint block : SV_GroupID) {
    Frustum f = frusta[0];
    if (lane < 16) mask[lane] = 0;
    GroupMemoryBarrierWithGroupSync();
    if (index < f.count) {
        bool detail;
        if (inside(blades[index], f, detail)) {
            uint bit = 1u << (lane & 31);
            InterlockedOr(mask[lane >> 5], bit);
            if (detail) InterlockedOr(mask[8 + (lane >> 5)], bit);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane < 16) runs[2*f.blocks + block*16 + lane] = mask[lane];
    if (lane < 2) {
        uint total = 0;
        [unroll] for (uint i = 0; i < 8; ++i) total += countbits(mask[8*lane+i]);
        runs[f.blocks*lane+block] = total;
    }
}

groupshared uint sums[256];

// A few hundred counts fit in cache for this patch. Reduce preceding
// blocks in parallel, then use an exclusive bit rank within this block.
// Stable scatter also fixes the winner for exactly equal D32 samples.
[shader("compute")]
[numthreads(256,1,1)]
void grassCompact(uint3 thread : SV_DispatchThreadID, uint lane : SV_GroupIndex, uint3 group : SV_GroupID) {
    Frustum f = frusta[0];
    uint index = thread.x;
    uint block = group.x, list = group.y;
    uint base = list*f.blocks;
    if (lane < 8) mask[lane] = runs[2*f.blocks + block*16 + 8*list + lane];
    uint total = 0;
    for (uint i = lane; i < block; i += 256) total += runs[base+i];
    sums[lane] = total;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint halfSize = 128; halfSize > 0; halfSize >>= 1) {
        if (lane < halfSize) sums[lane] += sums[lane + halfSize];
        GroupMemoryBarrierWithGroupSync();
    }
    uint first = sums[0];
    if (lane == 0 && block + 1 == f.blocks) {
        uint drawn = first + runs[base+block];
        uint arg = 5*list;
        indirect[arg] = list == 0 ? f.vertices : f.detailVertices;
        indirect[arg+1] = min(drawn, f.count);
        indirect[arg+2] = list*(f.vertices+2);
        indirect[arg+3] = 0;
        indirect[arg+4] = drawn > f.count ? drawn - f.count : 0;
    }
    uint word = lane >> 5;
    uint bit = 1u << (lane & 31);
    if (index >= f.count || (mask[word] & bit) == 0) return;
    uint slot = first + countbits(mask[word] & (bit-1));
    [unroll] for (uint i = 0; i < 7; ++i) slot += i < word ? countbits(mask[i]) : 0;
    if (slot >= f.count) return;
    Blade blade = animatedBlade(index);
    compacted[list*f.count+slot] = uint2(index,blade.id);
    // Compare the actual vertex function with its zero-bend counterpart
    // on capture only. XYZ is in world metres, W is the horizontal excursion.
    if (list == 0 && f.capture != 0) {
        float3 n, tint; float2 uv;
        float3 point = leafPoint(blade,6,f.eye,n,uv,tint);
        blade.bend = 0;
        float3 calm = leafPoint(blade,6,f.eye,n,uv,tint);
        tips[slot] = float4(point,length(point.xy-calm.xy));
    }
}
