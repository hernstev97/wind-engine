// Fixed-volume columns. Positions are metres from the first surface vertex.
// Sorted SoA lanes: xy, velocity, immutable identity + depth, bed + peak CFL, contact count + tangential speed.
struct Params {
    uint count, stride; float inverseRadius; uint side;
    float radius, volume, dx, dt;
    uint reset, blocks, contacts;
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

static const float gravity = 9.81;
static const float pi = 3.14159265;
uint key(float2 pos) {
    uint2 c = uint2(pos * p.inverseRadius) + 1;
    return c.x + c.y * p.stride;
}

[numthreads(256,1,1)]
void sphHash(uint i : SV_DispatchThreadID) {
    if (i >= p.count) return;
    if (p.reset != 0) {
        incoming[i] = seed[i];
        incoming[i+p.count] = 0;
        incoming[i+2*p.count] = float2(float(i),0);
        incoming[i+3*p.count] = 0;
    }
    InterlockedAdd(counts[key(incoming[i])],1);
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
    InterlockedAdd(counts[key(pos)],1,dst);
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
    float2 grad = terrain(x).yz - pressure*(30*p.volume/(pi*p.radius*p.radius*p.radius));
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
            float eta = particles[j+3*p.count].x+h;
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
