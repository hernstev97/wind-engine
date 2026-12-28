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
    float prev = 0;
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
                prev += w*foam[at+int2(0,(1-slice)*p.side)];
                [unroll] for(uint h=0;h<3;++h) uv[h]+=w*charts[j+(h+3*(1-slice))*n];
            }
        }
    }
    [unroll] for(uint h=0;h<3;++h) {
        bool restart = !wet || p.reset!=0 || p.tickMod%30==10*h;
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
    float turbidity = saturate(.15*rapid + .85*max(wall,smoothstep(1,7,shear+compression)) + impact);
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
        offset[k]=charts[i+b];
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

// Compact the live stream into one indirect draw. One instance at most per ID.
// After re-entry only a short-lived optical mist parcel remains.
[numthreads(128,1,1)]
void sphJets(uint id : SV_DispatchThreadID) {
    if(id>=p.count) return;
    float4 state = flights[id];
    if(state.w==0) return;
    float4 launch = flights[id+p.count];
    if(state.w<0 && launch.w<.24) return;
    float3 v = float3(launch.xy,-gravity*state.w);
    float seed = float(id*2654435761u)*2.3283064e-10;
    if(state.w<0) {
        float t = -state.w;
        float angle = seed*2*pi;
        v = float3(cos(angle),sin(angle),(.65+2.55*frac(173*seed))*saturate(launch.w/.7));
        v.xy = v.xy*(.4+1.4*frac(719*seed))+.3*launch.xy;
        state.xyz += t*v;
        state.z -= .5*gravity*t*t;
        v.z -= gravity*t;
    }
    uint dst;
    jets.InterlockedAdd(4,1,dst);
    jets.Store4(16+dst*32,asuint(state));
    jets.Store4(32+dst*32,asuint(float4(v,seed)));
}
