// Two disjoint R16F slices, alternating at the 60 Hz simulation tick.
// Store displacements from identity, so resets and dry samples have zero offset.
[[vk::binding(15,0)]] RWStructuredBuffer<float2> charts;
[[vk::binding(16,0)]] [[vk::image_format("r16f")]] RWTexture2D<float> foam;

uint indexOf(int2 c) {
    c = clamp(c,0,int(p.side)-1);
    return c.x + c.y*p.side;
}

float4 hydraulic(int2 c, uint i) {
    uint j = indexOf(c);
    // Avoid tracing through solid banks or between disconnected levels.
    return film[j].y>0 && ground[j].w>0 &&
           abs(ground[j].x-ground[i].x)<=1.5*p.dx ? flow[j] : flow[i];
}

[numthreads(128,1,1)]
void sphTransport(uint i : SV_DispatchThreadID) {
    uint n = p.side*p.side;
    if (i>=n) return;
    int2 c = int2(i%p.side,i/p.side);
    uint slice = p.tickMod%2;
    bool wet = film[i].y>0 && ground[i].w>0;
    float2 v = option(8) ? float2(p.current,0) : flow[i].xy;
    float2 back = float2(c)-v/(60*p.dx);
    int2 a = int2(floor(back));
    float2 f = frac(back);
    float prev = 0, suspended = 0;
    float2 uv[3] = {float2(0),float2(0),float2(0)};
    if (wet && p.reset==0) {
        // Reject traces that jump a dry cell even at the Courant speed cap.
        bool valid = true;
        [unroll] for(int step=1;step<=3;++step) {
            uint j = indexOf(int2(round(lerp(float2(c),back,step/3.))));
            valid = valid && film[j].y>0 && ground[j].w>0 &&
                    abs(ground[j].x-ground[i].x)<=1.5*p.dx;
        }
        [unroll] for(int k=0;k<4;++k) {
            int2 at = a+int2(k%2,k/2);
            uint j = indexOf(at);
            float w = (k%2!=0 ? f.x : 1-f.x)*(k/2!=0 ? f.y : 1-f.y);
            if (valid && all(at>=0) && all(at<int(p.side)) && film[j].y>0 && ground[j].w>0) {
                suspended += w*charts[j+(7-slice)*n].x;
                prev += w*foam[at+int2(0,(1-slice)*p.side)];
                [unroll] for(uint h=0;h<3;++h) uv[h]+=w*charts[j+(h+3*(1-slice))*n];
            }
        }
    }
    [unroll] for(uint h=0;h<3;++h) {
        bool restart = !wet || p.reset!=0 || p.tickMod%15==5*h;
        charts[i+(h+3*slice)*n] = restart ? float2(0) : uv[h]-v/60;
    }
    float4 dx = hydraulic(c+int2(1,0),i)-hydraulic(c-int2(1,0),i);
    float4 dy = hydraulic(c+int2(0,1),i)-hydraulic(c-int2(0,1),i);
    float compression = max(0,-dx.x-dy.y)/(2*p.dx);
    float shear = length(float2(dx.y,dy.x))/(2*p.dx);
    float headSlope = length(float2(dx.z,dy.z))/(2*p.dx*gravity*1000);
    float speed = length(v);
    float rapid = smoothstep(.25,1.4,speed);
    // Grazing flow along an open bank carries much less normal energy
    // than a stream impinging on a rock of the same height.
    float2 slope = ground[i].yz;
    float incidence = abs(dot(v,slope))*rsqrt(max(.01,dot(slope,slope)));
    float wall = (1-smoothstep(.02,.16,ground[i].w))*rapid*smoothstep(.08,.75,incidence);
    float bore = smoothstep(4,16,compression+.4*shear)*smoothstep(.2,1.6,headSlope);
    float step = smoothstep(.36,1.6,abs(dot(slope,v)))*rapid;
    float impact = 0;
    if(option(2)) impact = saturate(float(impacts[i]));
    float source = max(impact,max(max(wall,step),bore)*smoothstep(.035,.15,flow[i].w));
    // Entrain sediment gradually, then let suspended grains settle along
    // their own trajectories. A static surface stays clear.
    float agitation = saturate(.025*rapid + max(wall,smoothstep(3,14,shear+compression)) + impact);
    float turbidity = wet ? lerp(suspended*.963,1.,.24*agitation) : 0;
    charts[i+(6+slice)*n] = float2(turbidity,0);
    if(option(8)) source = p.reset!=0 && length(float2(c)*p.dx-float2(3,4))<.32 ? 1 : 0;
    float amount = option(8) ? source : saturate(.095*source+impact);
    float value = lerp(prev*exp2(-1./42),1.,amount);
    foam[c+int2(0,slice*p.side)] = wet && option(1) ? value : 0;
    film[i+9*n] = float4(0,wet ? source : 0,wet ? turbidity : 0,0);
}

[numthreads(128,1,1)]
void sphDetail(uint i : SV_DispatchThreadID) {
    uint n = p.side*p.side;
    if(i>=n) return;
    int2 c = int2(i%p.side,i/p.side);
    uint slice = p.tickMod%2;
    float mu = 0;
    float2 offset[3];
    [unroll] for(uint k=0;k<3;++k) {
        uint b = (k+slice*3)*n;
        // Filter display coordinates only. The transport slices and the
        // R16F mass tracer continue to advect at the full solver rate.
        float2 sum = 0;
        float weight = 0;
        [unroll] for (int y=-1;y<=1;++y) {
            [unroll] for (int x=-1;x<=1;++x) {
                uint q = indexOf(c+int2(x,y));
                float a = film[q].y>0 && ground[q].w>0 && abs(ground[i].x-ground[q].x)<.21 ?
                          (2-abs(x))*(2-abs(y)) : 0;
                sum += charts[q+b]*a;
                weight += a;
            }
        }
        offset[k] = weight>0 ? sum/max(weight,1) : charts[i+b];
        float2 dx = (charts[indexOf(c+int2(1,0))+b]-charts[indexOf(c-int2(1,0))+b])/(2*p.dx)+float2(1,0);
        float2 dy = (charts[indexOf(c+int2(0,1))+b]-charts[indexOf(c-int2(0,1))+b])/(2*p.dx)+float2(0,1);
        // Spectral radius of Green strain (D^T D-I)/2.
        float a = dot(dx,dx)-1, d = dot(dy,dy)-1;
        mu = max(mu,.25*(abs(a+d)+length(float2(a-d,2*dot(dx,dy)))));
    }
    film[i+9*n].x = foam[c+int2(0,slice*p.side)];
    film[i+9*n].w = exp(-.7*mu);
    film[i+10*n] = float4(offset[0],offset[1]);
    film[i+11*n] = float4(offset[2],flow[i].xy);
}

// Each airborne column votes for its actual launch cell. Four fixed-point
// moments and the occupied interval in flight time reconstruct a continuous
// ballistic sheet. These are rendering samples only, never extra mass.
uint binBase(uint i) { return p.side*p.side + i*7; }

[numthreads(128,1,1)]
void sphJets(uint id : SV_DispatchThreadID) {
    if(id>=p.count) return;
    float4 state = flights[id];
    if(state.w==0) return;
    float4 launch = flights[id+p.count];
    if(state.w>0) {
        // The airborne record stores the launch index as an exact float.
        // Check before conversion and before addressing either buffer.
        if (!(launch.w >= 0 && launch.w < float(p.side*p.side))) return;
        uint cell = uint(launch.w);
        uint b = binBase(cell);
        float3 moment = float3(launch.xy,launch.z-ground[cell].x);
        int3 q = int3(round(clamp(moment,-63.,63.)*128));
        InterlockedAdd(impacts[b],1);
        InterlockedAdd(impacts[b+1],uint(q.x));
        InterlockedAdd(impacts[b+2],uint(q.y));
        InterlockedAdd(impacts[b+3],uint(q.z));
        InterlockedMax(impacts[b+4],asuint(state.w));
        InterlockedMax(impacts[b+5],~asuint(state.w));
        return;
    }
    // A landing marks the end of the water sheet, even though its
    // short-lived optical spray is no longer in the airborne mass sum.
    float2 origin = state.xy-launch.xy*launch.w;
    int2 cell = int2(round((origin-launch.xy*p.dt)/p.dx));
    InterlockedMax(impacts[binBase(indexOf(cell))+6],asuint(launch.w));
    if(launch.w<.18) return;
    float seed = float(id*2654435761u)*2.3283064e-10;
    float t = -state.w;
    float angle = seed*2*pi;
    float3 v = float3(cos(angle),sin(angle),(.85+2.7*frac(173*seed))*saturate(launch.w/.7));
    v.xy = v.xy*(.4+1.4*frac(719*seed))+.25*launch.xy;
    state.xyz += t*v;
    state.z -= .5*gravity*t*t;
    v.z -= gravity*t;
    uint dst;
    jets.InterlockedAdd(20,1,dst);
    jets.Store4(48+dst*32,asuint(state));
    jets.Store4(64+dst*32,asuint(float4(v,seed)));
}

float4 section(int2 c, int2 along, out float youngest, out bool landed) {
    float4 sum = 0;
    youngest = 1e6;
    landed = false;
    uint k = indexOf(c);
    [unroll] for(int j=-5;j<=5;++j) {
        uint i = indexOf(c+j*along);
        uint b = binBase(i);
        float weight = 6-abs(j);
        uint count = impacts[b];
        if(count==0 || abs(ground[i].x-ground[k].x)>.32) continue;
        float3 q = float3(int(impacts[b+1]),int(impacts[b+2]),int(impacts[b+3]))/128;
        sum += weight*float4(q.xy,q.z+ground[i].x*count,count);
        landed = landed || impacts[b+6]>0;
        youngest = min(youngest,asfloat(~impacts[b+5]));
    }
    return float4(sum.xyz/max(1,sum.w),sum.w);
}

// A sheet thins under gravity. Measuring a cell's mass against the full
// drop height mistakes fast, thin parts of that sheet for open edges.
// Reconstruct support at the lip, over the same kernel as the trajectory.
float sampledFlight(int2 c, int2 along, out bool established) {
    established = false;
    uint center = indexOf(c);
    int2 across = along.yx;
    float bed = ground[center].x;
    // A two-level reach flows across the common face towards +X.
    // The upstream side of an ascending bank is not a second spillway,
    // even if the trajectory kernel still overlaps a falling column.
    float downstream = ground[indexOf(c+across)].x;
    float drop = bed-(option(16) ? downstream : min(ground[indexOf(c-across)].x,downstream));
    if (drop<=1.5*p.dx) return 0;
    float volume = 0, flight = 0;
    [unroll] for (int j=-5; j<=5; ++j) {
        uint k = indexOf(c+j*along);
        uint b = binBase(k);
        if (impacts[b]==0 || abs(ground[k].x-bed)>.32) continue;
        volume += (6-abs(j))*impacts[b];
        flight = max(flight,asfloat(impacts[b+4]));
    }
    // A wet, actively spilling lip needs only a resolved launch column.
    // A detached jet must still resolve its airborne cross-section.
    // Subcell splashes stay in the spray stream, never an opaque fringe.
    float fall = .5*gravity*flight*flight;
    float height = film[center].y>p.dx ? 2*p.dx : max(2*p.dx,fall);
    bool resolved = p.volume*volume >= 36*p.dx*p.dx*height;
    established = resolved && flight>=.24;
    // A continuous, two-cell-deep film can feed a short interval between
    // sparse airborne samples. It cannot start a strip on its own.
    return resolved || film[center].y>=2*p.dx ? flight : 0;
}

// The oldest sampled parcel measures the leading front, not the lateral
// boundary. A young column inside a wet spill must not create two free
// edges that fan across each other and shade the rock over the sheet.
float sheetFlight(int2 c, int2 along) {
    bool established;
    float flight = sampledFlight(c,along,established);
    if (established) return flight;
    uint center = indexOf(c);
    if (!option(16) || flight<=0 || film[center].y<=p.dx) return 0;

    // Interpolate only between established fronts within one launch
    // kernel. Every intervening cell needs a wet lip, drop and sampled
    // trajectory. Reject the entire interval if it exceeds the radius.
    float2 front = 0;
    int2 distance = 0;
    [unroll] for (int j=0; j<2; ++j) {
        int2 step = (2*j-1)*along;
        [loop] for (int d=1; d<=5; ++d) {
            int2 at = c+d*step;
            uint k = indexOf(at);
            if (film[k].y<=p.dx || abs(ground[k].x-ground[center].x)>.32) return 0;
            float t = sampledFlight(at,along,established);
            if (t<=0) return 0;
            if (established) {
                front[j] = t;
                distance[j] = d;
                break;
            }
        }
        if (distance[j]==0) return 0;
    }
    int span = distance.x+distance.y;
    if (span-1>5) return 0;
    return max(flight,lerp(front.x,front.y,float(distance.x)/float(span)));
}

[numthreads(128,1,1)]
void sphSheet(uint i : SV_DispatchThreadID) {
    if(i>=p.side*p.side) return;
    int2 c = int2(i%p.side,i/p.side);
    // In a two-level reach the common face of the upper and lower grids
    // owns the free fall. Hops off sloping banks still contribute their
    // mass, foam and spray, but a second strip there would replace the
    // main fall with the opaque background where its fringe fades out.
    if (option(16) && c.x+1!=int(p.side)/2) return;
    float2 g = ground[i].yz;
    int2 along = option(16) || abs(g.x)>abs(g.y) ? int2(0,1) : int2(1,0);
    uint next = indexOf(c+along);
    if(next==i || abs(ground[i].x-ground[next].x)>.32) return;
    float2 front = float2(sheetFlight(c,along),sheetFlight(c+along,along));
    if (any(front<=0)) return;
    uint dst;
    jets.InterlockedAdd(4,1,dst);
    uint address = 48+p.count*32+dst*80;
    [unroll] for(int j=0;j<2;++j) {
        int2 at = c+along*j;
        uint k = indexOf(at);
        float youngest;
        bool landed;
        float4 mean = section(at,along,youngest,landed);
        // A resolved wet lip supplies water continuously between launches.
        // The youngest sampled parcel can be much older than its neighbour
        // in a thin strand. Its age only bounds a detached leading edge.
        bool attached = option(16) && film[k].y>p.dx;
        float start = attached ? 0 : max(0,youngest-1./60);
        float h = lerp(ground[k].x+max(.002,film[k].y),mean.z,smoothstep(0,.1,start));
        // Intersect the reconstructed trajectory with the actual receiving
        // surface. A mean of neighbouring trajectories can otherwise stop
        // in mid-air at a sloping abutment. Keep a free leading edge until
        // this part of the sheet has actually reached the pool.
        float end = front[j]+.012;
        if(landed) {
            for(int step=0;step<24;++step) {
                int2 x = int2(round(float2(at)+mean.xy*end/p.dx));
                uint cell = indexOf(x);
                float head = ground[cell].x+max(0,film[cell].y);
                if(mean.z-.5*gravity*end*end < head-.04) break;
                end += 1./60;
            }
        }
        float2 edge = 0;
        [unroll] for (int side=-1; side<=1; side+=2) {
            [loop] for (int d=1; d<=8; ++d) {
                uint q = indexOf(at+side*d*along);
                if (sheetFlight(at+side*d*along,along)<=0 || abs(ground[q].x-ground[k].x)>.32) {
                    // Only a bank within the support of the launch filter
                    // can anchor this edge. Keep open edges in free flight.
                    float bank = ground[indexOf(at+side*(d+5)*along)].x;
                    float nearBank = smoothstep(-.18,-.03,bank-h);
                    edge = float2(side*(1-smoothstep(1,9,d)),nearBank);
                    break;
                }
            }
        }
        jets.Store2(address+40*j+32,asuint(edge));
        jets.Store4(address+40*j,asuint(float4(float2(at)*p.dx,h,start)));
        jets.Store4(address+40*j+16,asuint(float4(mean.xy,end,mean.z)));
    }
}
