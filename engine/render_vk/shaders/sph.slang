// Fixed-volume columns. Positions are metres from the first surface vertex.
// Sorted SoA lanes: xy, velocity, immutable identity + depth, bed + peak CFL, contact count + tangential speed.
struct Params {
    uint count, stride; float inverseRadius; uint side;
    float radius, volume, dx, dt;
    uint reset, blocks, contacts, flags;
    float current; uint tickMod;
};
[[vk::push_constant]] ConstantBuffer<Params> p;
[[vk::binding(0,0)]] StructuredBuffer<float2> seed;
[[vk::binding(1,0)]] StructuredBuffer<float4> ground; // H, gradient XY, signed distance
[[vk::binding(2,0)]] RWStructuredBuffer<float2> particles;
[[vk::binding(3,0)]] RWStructuredBuffer<float2> incoming;
[[vk::binding(4,0)]] RWStructuredBuffer<uint> counts;
[[vk::binding(5,0)]] RWStructuredBuffer<uint> starts;
[[vk::binding(6,0)]] RWStructuredBuffer<uint> sums;
[[vk::binding(7,0)]] RWStructuredBuffer<float4> gather;
[[vk::binding(8,0)]] RWStructuredBuffer<float4> blurred;
[[vk::binding(9,0)]] RWStructuredBuffer<float4> film;
// WIND-18 read-only producer interface: velocity XY, peak pressure Pa, kernel support.
[[vk::binding(10,0)]] RWStructuredBuffer<float4> flow;

[[vk::binding(11,0)]] StructuredBuffer<float4> impulses;

// Flight records are indexed by immutable identity, never by sorted rank.
// The reserved last scan bin is outside every fluid neighbour stencil.
[[vk::binding(12,0)]] RWStructuredBuffer<float4> flights;
[[vk::binding(13,0)]] RWByteAddressBuffer jets;
[[vk::binding(14,0)]] RWStructuredBuffer<uint> impacts;
bool option(uint bit) { return (p.flags & bit) != 0; }
static const float gravity = 9.81;
static const float pi = 3.14159265;
uint key(float2 pos) {
    uint2 c = uint2(pos * p.inverseRadius) + 1;
    return c.x + c.y * p.stride;
}

uint binOf(uint i) {
    if (option(2) && flights[uint(incoming[i+2*p.count].x)].w>0) return p.blocks*256-1;
    return key(incoming[i]);
}

[numthreads(256,1,1)]
void sphHash(uint i : SV_DispatchThreadID) {
    if (i >= p.count) return;
    if (p.reset != 0) {
        incoming[i] = seed[i];
        incoming[i+p.count] = float2(p.current,0);
        incoming[i+2*p.count] = float2(float(i),0);
        incoming[i+3*p.count] = 0;
    }
    InterlockedAdd(counts[binOf(i)],1);
}

// Two-level exclusive scan. All 256 lanes participate including padded bins.
groupshared uint scratch[256];
uint scan(uint lane, uint v) {
    scratch[lane] = v;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint s=1; s<256; s*=2) {
        uint add = lane >= s ? scratch[lane-s] : 0;
        GroupMemoryBarrierWithGroupSync();
        scratch[lane] += add;
        GroupMemoryBarrierWithGroupSync();
    }
    return scratch[lane]-v;
}

[numthreads(256,1,1)]
void sphScan(uint i : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    uint n = counts[i];
    uint first = scan(lane,n);
    starts[i] = first;
    if (lane==255) sums[i/256] = first+n;
}

[numthreads(256,1,1)]
void sphBlocks(uint lane : SV_GroupIndex) {
    uint n = sums[lane];
    sums[lane] = scan(lane,n);
}

[numthreads(256,1,1)]
void sphOffsets(uint i : SV_DispatchThreadID) {
    uint first = starts[i] + sums[i/256];
    counts[i] = starts[i] = first;
}

[numthreads(256,1,1)]
void sphSort(uint i : SV_DispatchThreadID) {
    if (i >= p.count) return;
    float2 pos = incoming[i];
    uint dst;
    InterlockedAdd(counts[binOf(i)],1,dst);
    particles[dst] = pos;
    particles[dst+p.count] = incoming[i+p.count];
    particles[dst+2*p.count] = incoming[i+2*p.count];
    particles[dst+4*p.count] = incoming[i+3*p.count];
}

float4 terrain(float2 pos) {
    float2 q = clamp(pos/p.dx,0,float(p.side-1));
    uint2 xy = min(uint2(q),p.side-2);
    float2 f = q-float2(xy);
    uint k = xy.x+xy.y*p.side;
    return lerp(lerp(ground[k],ground[k+1],f.x),
                lerp(ground[k+p.side],ground[k+p.side+1],f.x),f.y);
}

// A one-bin guard ring makes each of the three neighbour rows contiguous.
float poly6(float2 d) {
    float a = saturate(1-dot(d,d));
    return a*a*a;
}

[numthreads(128,1,1)]
void sphDensity(uint i : SV_DispatchThreadID) {
    if (i >= p.count) return;
    if (option(2) && i>=starts[p.blocks*256-1]) {
        particles[i+3*p.count] = float2(0,particles[i+2*p.count].y);
        particles[i+2*p.count].y = 0;
        return;
    }
    float2 x = particles[i];
    uint k = key(x)-p.stride-1;
    float w = 0;
    [unroll] for (uint r=0; r<3; ++r,k+=p.stride) {
        uint end = starts[k+3];
        for (uint j=starts[k]; j<end; ++j) w += poly6((x-particles[j])/p.radius);
    }
    float h = w * (4*p.volume/(pi*p.radius*p.radius));
    float courant = particles[i+2*p.count].y;
    particles[i+2*p.count].y = h;
    particles[i+3*p.count] = float2(terrain(x).x, courant);
}

[numthreads(128,1,1)]
void sphForce(uint i : SV_DispatchThreadID) {
    if (i >= p.count) return;
    float2 x = particles[i], v = particles[i+p.count];
    float2 idDepth = particles[i+2*p.count];
    if (option(2) && i>=starts[p.blocks*256-1]) {
        incoming[i] = x + v*p.dt;
        incoming[i+p.count] = v;
        incoming[i+2*p.count] = float2(idDepth.x,particles[i+3*p.count].y);
        incoming[i+3*p.count] = particles[i+4*p.count];
        return;
    }
    uint k = key(x)-p.stride-1;
    float2 pressure = 0, viscosity = 0;
    float weight = 0;
    [unroll] for (uint r=0; r<3; ++r,k+=p.stride) {
        uint end = starts[k+3];
        for (uint j=starts[k]; j<end; ++j) {
            float2 d = (x-particles[j])/p.radius;
            float rr = max(dot(d,d),1e-8);
            float a = saturate(1-sqrt(rr));
            pressure += d * (a*a*rsqrt(rr));
            viscosity += (particles[j+p.count]-v)*a;
            weight += a;
        }
    }
    // -g grad(h+H), normalized positive Laplacian viscosity and bed drag.
    float2 slope = terrain(x).yz;
    float2 grad = slope - pressure*(30*p.volume/(pi*p.radius*p.radius*p.radius));
    if (option(2)) {
        // At an open ledge the kernel loses its downstream neighbours.
        // Bound the one-sided pressure slope as well as the bed term by
        // the resolved face slope. Gravity beyond it belongs to the jet.
        float2 hydraulic = grad-slope;
        grad = select(abs(slope)>1.5,clamp(hydraulic,-1.5,1.5),grad);
    }
    v += .32*viscosity/max(1,weight) - p.dt*gravity*grad;
    // Closest point on each swept segment. Split the once-per-tick
    // impulse over the SPH steps and normalize the quadratic disk kernel.
    for (uint j=0; j<p.contacts; ++j) {
        float4 end = impulses[2*j], sweep = impulses[2*j+1];
        float2 delta = x-end.xy;
        delta += sweep.xy*saturate(-dot(delta,sweep.xy)/max(1e-8,dot(sweep.xy,sweep.xy)));
        float2 d = delta/end.z;
        float w = saturate(1-dot(d,d));
        float mass = 1000*pi*end.z*end.z*max(.03,idDepth.y)/3;
        float2 kick = .55*end.w*d + sweep.zw/mass;
        v += w*w*(60*p.dt)*kick;
    }
    if (option(4)) {
        // Relax perturbations, preserving the pump's mean discharge.
        float edge = min(x.x,float(p.side-1)*p.dx-x.x);
        float layer = saturate(1-edge/(10*p.dx));
        float2 target = float2(p.current,0);
        v += target*(.65*p.dt);
        v = lerp(v,target,1-exp(-22*p.dt*layer*layer));
    }
    if (p.flags!=0 && idDepth.y < p.dx) {
        // Under-resolved runup: damp the uphill component only.
        float2 n = slope*rsqrt(max(1e-8,dot(slope,slope)));
        v -= n*max(0,dot(n,v))*(1-saturate(idDepth.y/p.dx));
    }
    v /= 1 + p.dt*.65;
    float wave = sqrt(gravity*idDepth.y);
    float cap = max(0,.82*p.radius/p.dt-wave);
    v *= min(1,cap*rsqrt(max(dot(v,v),1e-10)));
    incoming[i] = x + p.dt*v;
    incoming[i+p.count] = v;
    float cfl = (length(v)+wave)*p.dt/p.radius;
    incoming[i+2*p.count] = float2(idDepth.x,max(cfl,particles[i+3*p.count].y));
    incoming[i+3*p.count] = particles[i+4*p.count];
}

[numthreads(128,1,1)]
void sphContact(uint i : SV_DispatchThreadID) {
    if (i >= p.count) return;
    float2 x = incoming[i], v = incoming[i+p.count];
    float limit = float(p.side-1)*p.dx;
    if (option(2)) {
        uint id = uint(incoming[i+2*p.count].x);
        float4 jet = flights[id];
        uint2 cell = uint2(round(clamp(x,0,limit)/p.dx));
        uint k = cell.x+cell.y*p.side;
        float bed = ground[k].x;
        float level = bed+max(0,film[k].y);
        if (jet.w>0) {
            float4 launch = flights[id+p.count];
            jet.w += p.dt;
            jet.z = launch.z - .5*gravity*jet.w*jet.w;
            jet.xy = x;
            if (jet.z>level && all(x>=0) && all(x<=limit)) {
                flights[id] = jet;
                return;
            }
            // Return this exact column and horizontal momentum to the hash.
            // Vertical kinetic energy aerates the receiving cell.
            InterlockedAdd(impacts[k],1);
            flights[id+p.count].w = jet.w;
            jet.w = -p.dt;
            flights[id] = jet;
        } else {
            if (jet.w<0) flights[id].w = jet.w<-.42 ? 0 : jet.w-p.dt;
            uint2 old = uint2(round(particles[i]/p.dx));
            uint j = old.x+old.y*p.side;
            float high = ground[j].x;
            float gap = length(float2(cell)-float2(old))*p.dx;
            if (high-bed>1.5*gap && high>level && film[j].y>0 && ground[j].w>0 && ground[k].w>0) {
                float height = high + max(.003,film[j].y);
                flights[id] = float4(x,height,.000001);
                flights[id+p.count] = float4(v,height,float(j));
                return;
            }
            if (bed-high>1.5*gap && bed>high+max(0,film[j].y)) {
                if (old.x!=cell.x) v.x=0;
                if (old.y!=cell.y) v.y=0;
                x = particles[i];
            }
        }
    }
    if (option(4) && x.x>limit) {
        x.x -= limit;
        v = float2(p.current,0);
    }
    float2 wall = clamp(x,0,limit);
    v = select(x==wall,v,float2(0));
    x = wall;
    float distance = terrain(x).w;
    if (distance < .005) {
        float2 offset = float2(.5*p.dx,0);
        float2 n = float2(terrain(x+offset).w-terrain(x-offset).w,
                          terrain(x+offset.yx).w-terrain(x-offset.yx).w);
        n *= rsqrt(max(dot(n,n),1e-12));
        x += (.005-distance)*n;
        v -= min(0,dot(n,v))*n;
        float2 hit = incoming[i+3*p.count];
        incoming[i+3*p.count] = float2(hit.x+1,max(hit.y,abs(dot(float2(-n.y,n.x),v))));
    }
    incoming[i] = clamp(x,0,limit);
    incoming[i+p.count] = v;
}

[numthreads(128,1,1)]
void sphGather(uint i : SV_DispatchThreadID) {
    if (i >= p.side*p.side) return;
    float2 x = float2(i%p.side,i/p.side)*p.dx;
    uint k = key(x)-p.stride-1;
    float4 a = 0;
    float peak = 0;
    [unroll] for (uint r=0; r<3; ++r,k+=p.stride) {
        uint end = starts[k+3];
        for (uint j=starts[k]; j<end; ++j) {
            float w = poly6((x-particles[j])/p.radius);
            float h = particles[j+2*p.count].y;
            float base = particles[j+3*p.count].x;
            // Do not smooth the pool into the upstream head across an air gap.
            if (option(2) && abs(base-ground[i].x) > max(.22, 3*p.dx)) w = 0;
            float eta = base+h;
            a += w*float4(eta,particles[j+p.count],1);
            peak = max(peak,w>0 ? h : 0);
        }
    }
    // Smooth particle heads (rather than lifting the slope of a dry bank).
    float support = a.w*4*p.volume/(pi*p.radius*p.radius);
    flow[i] = float4(a.yz/max(1e-7,a.w),peak*gravity*1000,support);
    gather[i] = float4(a.xyz/max(1e-7,a.w),1)*smoothstep(0,.13,support);
}

float4 filterAxis(uint i, bool vertical) {
    int step = vertical ? int(p.side) : 1;
    int x = vertical ? int(i/p.side) : int(i%p.side);
    float4 a = 0;
    [unroll] for (int j=-12; j<=12; ++j) {
        int at = int(i)+(clamp(x+j,0,int(p.side)-1)-x)*step;
        if (option(2) && abs(ground[i].x-ground[at].x)>max(.22,1.5*max(1,abs(j))*p.dx)) continue;
        a += (vertical ? blurred[at] : gather[at])*exp(-.032*float(j*j));
    }
    return a;
}

[numthreads(128,1,1)]
void sphBlur(uint i : SV_DispatchThreadID) {
    if (i < p.side*p.side) blurred[i] = filterAxis(i,false);
}

[numthreads(128,1,1)]
void sphSurface(uint i : SV_DispatchThreadID) {
    if (i >= p.side*p.side) return;
    float4 a = filterAxis(i,true);
    float bed = ground[i].x;
    float head = a.x/max(a.w,1e-6);
    // Signed clearance carries the extrapolated free surface behind a dry
    // triangle. The depth test clips its exact intersection, independent
    // of which of its three vertices happened to be wet.
    float d = lerp(-.01,head-bed,smoothstep(.85,5.5,a.w));
    if (option(4)) {
        // Split-field absorbing strip on the reconstructed head. Restore
        // the seeded depth and retain transverse divergence in phi. The
        // momentum strip in sphForce acts on the actual mobile columns;
        // never change their volume to damp the display boundary.
        uint x = i%p.side;
        float layer = saturate(1-float(min(x,p.side-1-x))/10);
        if (layer>0) {
            uint at = i+p.side*p.side;
            float2 memory = p.reset!=0 ? float2(max(d,0),0) : blurred[at].xy;
            float sigma = 22*layer*layer;
            float dv = flow[i+p.side<p.side*p.side ? i+p.side : i].y-flow[i>=p.side ? i-p.side : i].y;
            memory.y = .9*(memory.y-.1*sigma*dv/(120*p.dx));
            if(d>0 && memory.x>0) {
                d += (-sigma*(d-memory.x)+memory.y*memory.x)/60;
                d = max(0,d);
                head=bed+d;
            }
            blurred[at] = float4(memory,0,0);
        }
    }
    float decay = exp2(-1./60);
    float2 contact = 0;
    if (p.reset == 0) contact = film[i].zw*float2(1,decay);
    if (d>=.003) contact = float2(bed+d,1);
    else d = min(d,0);
    film[i] = float4(bed,d,contact);

    // At a cliff the same water plane crosses a whole range of heights.
    // Track exposure at world-aligned 1 cm levels around the local bed.
    // Include the dry side of a cut triangle so all three vertices can
    // answer the same fragment-height query. No history outside support.
    float first = floor(bed*100)-15;
    [unroll] for (uint j=0; j<8; ++j) {
        uint at = i+(j+1)*p.side*p.side;
        float4 level = (first+4*j+float4(0,1,2,3))*.01;
        float4 wet = smoothstep(.001,.036,head-level)*smoothstep(.85,5.5,a.w);
        if (p.reset == 0) wet = max(wet,film[at]*decay);
        film[at] = wet;
    }
}

#include "rapids.slang"
