#include "clusters.slang"

struct Candidate {
    float3 center; float radius;
    float3 axis; float cutoff;
    uint first; uint count; uint instance; uint lod;
};
struct Parameters {
    View previous;
    uint count; uint cull; uint history; uint pad;
};
struct Draw {
    uint count; uint instances; uint first; int base; uint instance;
};
[[vk::binding(1,1)]] StructuredBuffer<Candidate> clusters;
[[vk::binding(2,1)]] StructuredBuffer<Parameters> params;
[[vk::binding(3,1)]] StructuredBuffer<float> pyramid;
[[vk::binding(4,1)]] RWStructuredBuffer<uint> stats;
[[vk::binding(5,1)]] RWStructuredBuffer<Draw> draws;
[[vk::binding(6,1)]] RWStructuredBuffer<uint> deferred;

float3 viewSpace(float3 center, View v) {
    float3 d = center-v.eye;
    return float3(dot(v.right,d),-dot(v.up,d),dot(v.forward,d));
}

// Bound the projected sphere by its view-space cube. A near-plane crossing
// cannot be tested. The one-pixel guard covers jitter and subpixel snapping.
bool occluded(Candidate c, View v) {
    float3 center = viewSpace(c.center,v);
    float nearZ = center.z - c.radius;
    if (nearZ <= v.nearClip) return false;
    float farZ = center.z + c.radius;
    float2 a = (center.xy-c.radius)*float2(v.scaleX,v.scaleY);
    float2 b = (center.xy+c.radius)*float2(v.scaleX,v.scaleY);
    float2 size = float2(imageSize());
    float2 lo = (min(a/nearZ,a/farZ)*.5+.5)*size-1;
    float2 hi = (max(b/nearZ,b/farZ)*.5+.5)*size+1;
    if (any(hi < 0) || any(lo >= size)) return false;
    uint2 q = uint2(max(0,lo)) >> 2;
    uint2 r = uint2(min(size-1,hi)) >> 2;
    uint2 grid = (imageSize()+3)/4;
    uint start = 0;
    while (any(r-q > 2)) {
        start += grid.x*grid.y;
        grid = (grid+1)/2;
        q >>= 1;
        r >>= 1;
    }
    float nearest = v.farClip * (nearZ-v.nearClip) / ((v.farClip-v.nearClip)*nearZ);
    float farthest = 0;
    for (uint y=q.y;y<=r.y;++y)
        for (uint x=q.x;x<=r.x;++x)
            farthest = max(farthest,pyramid[start+y*grid.x+x]);
    return nearest > farthest + 0.000002;
}

void emitDraw(Candidate c, uint index, uint pass) {
    uint slot;
    InterlockedAdd(stats[pass],1,slot);
    // 10 bits for placement, 2 for level, 19 for cluster colour, 1 for recovery.
    uint tag = c.instance | (c.lod<<10) | (index<<12) | (pass<<31);
    Draw cmd = {c.count,1,c.first,0,tag};
    draws[pass*params[0].count+slot] = cmd;
    InterlockedAdd(stats[6],c.count/3);
}

[shader("compute")]
[numthreads(64,1,1)]
void classifyClusters(uint index : SV_DispatchThreadID) {
    if (index >= params[0].count) return;
    Candidate c = clusters[index];
    float coord = lodCoordinate(rocks[c.instance]);
    if (abs(coord-float(c.lod)) >= 1) {
        InterlockedAdd(stats[5],1);
        return;
    }
    InterlockedAdd(stats[7+c.lod],1);
    if (coord != float(c.lod)) InterlockedAdd(stats[10],1);
    if (params[0].cull != 0) {
        float3 v = viewSpace(c.center,camera);
        float2 s = float2(camera.scaleX,camera.scaleY);
        float2 guard = 1+2./float2(imageSize());
        if (v.z+c.radius < camera.nearClip || v.z-c.radius > camera.farClip ||
            any(abs(v.xy)*s > v.z*guard+c.radius*sqrt(guard*guard+s*s))) {
            InterlockedAdd(stats[3],1);
            return;
        }
        // Every face normal lies in the cone. Account for the maximum
        // origin shift from the sphere centre to any point on that face.
        float3 ray = c.center-camera.eye;
        if (c.cutoff < 1 && dot(ray,c.axis) > c.cutoff*length(ray)+c.radius) {
            InterlockedAdd(stats[4],1);
            return;
        }
        if (params[0].history != 0 && occluded(c,params[0].previous)) {
            uint at;
            InterlockedAdd(stats[2],1,at);
            deferred[at] = index;
            return;
        }
    }
    emitDraw(c,index,0);
}

[shader("compute")]
[numthreads(64,1,1)]
void recoverClusters(uint at : SV_DispatchThreadID) {
    if (at >= stats[2]) return;
    uint index = deferred[at];
    Candidate c = clusters[index];
    if (!occluded(c,camera)) emitDraw(c,index,1);
}
