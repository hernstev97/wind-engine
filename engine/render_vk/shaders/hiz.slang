// D32 LESS, clear=1: a tile occludes only up to its farthest sample.
// Ceil-sized levels retain the partial row and column of odd-sized views.
struct Reduction {
    uint2 size;
    uint sourceOffset;
    uint targetOffset;
    uint step;
};
[[vk::push_constant]] ConstantBuffer<Reduction> level;
[[vk::binding(13,0)]] Texture2D<float> depth;
[[vk::binding(3,1)]] RWStructuredBuffer<float> pyramid;

[shader("compute")]
[numthreads(8,8,1)]
void reduceDepth(uint2 xy : SV_DispatchThreadID) {
    uint2 origin = xy * level.step;
    if (any(origin >= level.size)) return;
    float z = 0;
    for (uint j = 0; j < level.step; ++j) {
        for (uint i = 0; i < level.step; ++i) {
            uint2 p = min(origin + uint2(i,j),level.size-1);
            float d = level.step == 4 ? depth.Load(int3(p,0))
                                      : pyramid[level.sourceOffset + p.y*level.size.x + p.x];
            z = max(d,z);
        }
    }
    uint stride = (level.size.x + level.step-1)/level.step;
    pyramid[level.targetOffset + xy.y*stride + xy.x] = z;
}
