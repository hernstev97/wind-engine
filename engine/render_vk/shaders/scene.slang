#include "view.slang"
#include "wind_sample.slang"
#include "scattering.slang"
#include "shadow_pcf.slang"
#include "sky_hillaire.slang"
#include "pbr_metallic_roughness.slang"

struct Bounds {
    float3 center; float radius;
    uint first; uint count; uint transformSlot; uint pad1;
};
struct RigidTransform {
    float3 center; float radiusOrBend;
    float4 rotation;
};
[[vk::binding(25,0)]] StructuredBuffer<RigidTransform> poses;

struct Command {
    uint indexCount; uint instanceCount; uint firstIndex; int vertexOffset; uint firstInstance;
};
[[vk::binding(0,0)]] StructuredBuffer<Bounds> bounds;
[[vk::binding(1,0)]] RWStructuredBuffer<Command> commands;

[[vk::binding(43,0)]] Texture2D<float4> shoreField;
[[vk::binding(36,0)]] StructuredBuffer<float4> wind;

// Let the driver remove the particle and sheet paths from ordinary lakes.
[[vk::constant_id(0)]] const bool localField = true;
[[vk::binding(44,0)]] ByteAddressBuffer bands;

struct Vertex {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 material;
    [[vk::location(3)]] uint id;
    [[vk::location(4)]] float3 pivot;
    [[vk::location(5)]] float moving;
    [[vk::location(6)]] float2 uv;
    [[vk::location(7)]] float4 tangent;
    [[vk::location(8)]] float metal;
    [[vk::location(9)]] float emission;
    [[vk::location(10)]] float wetnessOrDepth;
};

struct Varying {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 world;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 material;
    [[vk::location(3)]] nointerpolation uint id;
    [[vk::location(4)]] float2 uv;
    [[vk::location(5)]] float4 tangent;
    [[vk::location(6)]] nointerpolation float metal;
    [[vk::location(7)]] nointerpolation float emission;
    [[vk::location(8)]] centroid float wetnessOrDepth;
    [[vk::location(9)]] float3 crest;
    [[vk::location(10)]] float flowSpeed;
};

float3 turn(float3 p, float moving) {
    float s, c;
    sincos(moving * camera.angle, s, c);
    return float3(c * p.x + s * p.z, p.y, c * p.z - s * p.x);
}

float3 rotateRigid(float3 point, float4 q) {
    return point + 2.0 * cross(q.xyz, cross(q.xyz, point) + q.w * point);
}

float3 positionOf(Vertex v) {
    if (v.moving <= -2) {
        RigidTransform pose = poses[uint(-v.moving-2)];
        float3 p = v.position;
        if (v.moving == -2) p *= pose.radiusOrBend;
        else if (v.pivot.x > 0) {
            // Fixed ends, zero sag on the released rigid body.
            float u = p.x / v.pivot.x;
            p.z -= max(0,pose.radiusOrBend) * (1-u*u);
        }
        return pose.center + rotateRigid(p,pose.rotation);
    }
    if (v.moving < 0) return v.position + float3(0,camera.travel,0);
    return v.moving > 0 ? v.pivot + turn(v.position - v.pivot, v.moving) : v.position;
}

[shader("vertex")]
float4 shadowMain(Vertex v) : SV_Position {
    return float4(lightPoint(positionOf(v)), 1.0);
}

float2 surfaceSample(int2 at, int2 last) {
    float2 s = shoreField.Load(int3(clamp(at,0,last),0)).xy;
    return float2(s.x+s.y, s.y>0 ? 1 : 0);
}

bool flipCrest(int2 a, int2 last) {
    return terrainEnabled(8192) &&
        surfaceSample(a,last).x + surfaceSample(a+1,last).x <
        surfaceSample(a+int2(1,0),last).x + surfaceSample(a+int2(0,1),last).x;
}

float localHead(int2 a, float2 f, int2 last) {
    if (flipCrest(a,last)) {
        float s = f.x+f.y;
        return surfaceSample(a+int2(1,0),last).x*min(f.x,1-f.y)
             + surfaceSample(a+int2(0,1),last).x*min(f.y,1-f.x)
             + surfaceSample(a+int(s>1),last).x*abs(1-s);
    }
    return surfaceSample(a,last).x*(1-max(f.x,f.y)) + surfaceSample(a+1,last).x*min(f.x,f.y)
        + surfaceSample(a+(f.x>f.y ? int2(1,0) : int2(0,1)),last).x*abs(f.x-f.y);
}

// Smooth minimum with matching unit and zero tangents at the two ends.
float bankHead(float head, float ceiling, float radius) {
    float x = max(0,radius-abs(head-ceiling));
    return min(head,ceiling)-.25*x*x/radius;
}

// Continue the live centre-channel head under the banks. Average both
// along and across the current so a single column cannot tilt the shelf.
float poolCeiling(int x, int2 last, float sill) {
    float head = 0, weight = 0;
    int middle = (last.x+1)/2;
    [unroll] for (int i=-2; i<=2; ++i) {
        [unroll] for (int j=-2; j<=2; ++j) {
            float2 s = surfaceSample(int2(max(middle,x+i),middle+j),last);
            float k = s.y*(3-abs(i))*(3-abs(j));
            head += k*s.x;
            weight += k;
        }
    }
    return weight>0 ? bankHead(head/weight+2*wind[0].z,sill,wind[0].z) : sill;
}

void displace(int2 at, inout Varying result) {
    uint w,h;
    shoreField.GetDimensions(w,h);
    if (terrainEnabled(2048)) h = w;
    int2 last = int2(w,h)-1;
    float2 column = shoreField.Load(int3(at,0)).xy;
    float2 l = surfaceSample(at-int2(1,0),last);
    float2 r = surfaceSample(at+int2(1,0),last);
    float2 b = surfaceSample(at-int2(0,1),last);
    float2 t = surfaceSample(at+int2(0,1),last);
    // Extrapolate the fluid head over the last few cells of a convex
    // obstacle. The reconstructed head can lie above the solid sill here.
    // Avoid joining that head to the bottom of the rock with vertical fins.
    bool rockField = terrainEnabled(1048576);
    float sill = rockField ? wind[2].x : 0;
    // The pool is separate from the lip. The intervening free fall
    // is represented by the ballistic strips, not the SWE surface.
    bool lower = rockField && at.x>=int(w)/2 && wind[2].y < sill;
    if (lower) sill = wind[2].y;
    if (rockField && !lower && column.x > sill-.14) {
        float head = 0, weight = 0;
        [unroll] for (int j=-3;j<=3;++j) {
            [unroll] for (int i=-3;i<=3;++i) {
                float2 s = shoreField.Load(int3(clamp(at+int2(i,j),0,last),0)).xy;
                float k = s.x<=sill && s.y>0 && abs(s.x-column.x)<.8 ?
                          1./(1+i*i+j*j) : 0;
                head += k*(s.x+s.y);
                weight += k;
            }
        }
        float blend = smoothstep(sill-.14,sill,column.x);
        // Do not drop a full wet column to the sill where the last
        // neighbour just leaves the support radius. Across a shallow shelf
        // the kernel already supplies a continuous free surface.
        float level = lerp(column.x+column.y,head/max(.001,weight),saturate(weight*3));
        column.y = lerp(column.y,level-column.x,blend);
    }
    float z = column.x+column.y;
    if (column.y <= 0 && !terrainEnabled(2048)) {
        // Extend the free surface into the bank, never up a dry cliff.
        // Include both diagonal neighbours connected by grid edges. A
        // four-neighbour stencil leaves spikes at diagonal shore crossings.
        float2 sw = surfaceSample(at-1,last);
        float2 ne = surfaceSample(at+1,last);
        float count = l.y+r.y+b.y+t.y+sw.y+ne.y;
        float level = (l.x*l.y+r.x*r.y+b.x*b.y+t.x*t.y+sw.x*sw.y+ne.x*ne.y)/max(1,count);
        z = min(column.x-.01, count>0 ? level : column.x-.01);
    }
    // Reconstruct the interface across the last partial cell. An unsupported
    // column must not fold the surface up the wall or into the receiving pool.
    if (terrainEnabled(131072) && column.y <= 0) {
        float count = l.y+r.y+b.y+t.y;
        float level = (l.x*l.y+r.x*r.y+b.x*b.y+t.x*t.y)/max(1,count);
        if (count > 0 && (terrainEnabled(1048576) || abs(level-column.x) < .24))
            z = min(column.x-.003,level);
    }
    if (lower) {
        // Differentiate the very same bounded interface we rasterize.
        // Raw wet film far up a wall is not a second air/water boundary.
        float ceiling = poolCeiling(at.x,last,sill);
        float radius = wind[0].z;
        z = bankHead(z,ceiling,radius);
        l.x = bankHead(l.x,poolCeiling(at.x-1,last,sill),radius);
        r.x = bankHead(r.x,poolCeiling(at.x+1,last,sill),radius);
        b.x = bankHead(b.x,ceiling,radius);
        t.x = bankHead(t.x,ceiling,radius);
    }
    // Estimate a one-sided tangent at a waterfall lip. The pool across
    // the open face is not a neighbour on this surface.
    if (terrainEnabled(131072)) {
        if(abs(l.x-z)>.22) l.y=0;
        if(abs(r.x-z)>.22) r.y=0;
        if(abs(b.x-z)>.22) b.y=0;
        if(abs(t.x-z)>.22) t.y=0;
    }
    result.world.z = wind[0].w + z;
    result.wetnessOrDepth = z-column.x;
    float2 slope = float2((r.x-z)*r.y-(l.x-z)*l.y, (t.x-z)*t.y-(b.x-z)*b.y);
    slope /= max(1,float2(l.y+r.y,b.y+t.y))*wind[0].z;
    if (lower) {
        // Unresolved wall run-up is a contact film. Fade its optical
        // slope to the mean tangent before the head reaches the sill.
        float rise = shoreField[at].x+shoreField[at].y-z;
        slope *= 1-smoothstep(0,wind[0].z,rise);
    }
    result.normal = normalize(float3(-slope,1));
    // Unresolved slope spread at a hydraulic jump, in radians for small
    // slopes. Do not mix dry cliff samples into the water highlight.
    float2 bend = float2((r.x+l.x-2*z)*r.y*l.y,(t.x+b.x-2*z)*t.y*b.y);
    result.uv.x = min(1,length(bend)/wind[0].z);
}

// One height texture, sampled in metres from the southwest corner.
// Outside the selected pond the authored planar surface remains unchanged.
float lakeOffset(float2 p, float datum) {
    float4 grid = wind[290];
    uint w,h;
    shoreField.GetDimensions(w,h);
    float2 uv = (p-grid.xy)/(grid.z*float2(w,h));
    if (abs(grid.w-datum)>.0005 || any(uv<0) || any(uv>1)) return 0;
    return shoreField.SampleLevel(linearSampler,uv,0).x;
}

// The same diagonal and displaced corner samples are used for rendering,
// classification and the split near plane. Never use a delayed CPU probe.
[[vk::binding(66,0)]] RWByteAddressBuffer mediumOut;

void classifyEye() {
    float3 p[3] = {0,0,0};
    float3 depths = 0, sediment = 0;
    float turbidity = 0;
    bool valid = terrainEnabled(1u<<31);
    if (terrainEnabled(1024)) {
        uint w,h;
        shoreField.GetDimensions(w,h);
        if (terrainEnabled(2048)) h = w;
        float2 q = (camera.eye.xy-wind[0].xy)/wind[0].z-.5;
        int2 last = int2(w,h)-1;
        valid = all(q>=0) && all(q<=float2(last));
        if (valid) {
            int2 a = min(int2(q),last-1);
            float2 f = q-float2(a);
            bool flip = flipCrest(a,last);
            int2 v[3] = {a, a+1, a+(f.x>f.y ? int2(1,0) : int2(0,1))};
            if (flip) {
                v[0] = a+int2(1,0);
                v[1] = a+int2(0,1);
                v[2] = a+int(f.x+f.y>1);
            }
            [unroll] for (int i=0;i<3;i++) {
                Varying corner = (Varying)0;
                displace(v[i],corner);
                p[i] = float3((float2(v[i])-q)*wind[0].z,corner.world.z);
                depths[i] = corner.wetnessOrDepth;
                if (terrainEnabled(262144))
                    sediment[i] = wind[1].y*(terrainEnabled(524288) ? 1 :
                                  shoreField[v[i]+int2(0,9*w)].z);
            }
        }
    } else if (valid) {
        [unroll] for (int i=0;i<3;i++) {
            float4 corner = wind[803+i];
            float offset = terrainEnabled(16384) ? lakeOffset(corner.xy,corner.z) : 0;
            p[i] = float3(corner.xy-camera.eye.xy,corner.z+offset);
            depths[i] = corner.w+offset;
        }
    }
    float level = 0;
    float3 normal = float3(0,0,1);
    if (valid) {
        float3 n = cross(p[1]-p[0],p[2]-p[0]);
        normal = n/n.z;
        level = dot(p[0],normal);
        float3 weights = cross(float3(p[0].x,p[1].x,p[2].x),float3(p[0].y,p[1].y,p[2].y))/n.z;
        float depth = dot(weights,depths);
        turbidity = saturate(dot(weights,sediment));
        valid = depth > (terrainEnabled(1048576) ? .012 : 0) && camera.eye.z>=level-depth;
    }
    float height = valid ? camera.eye.z-level : 1e6;
    float3 plane = camera.nearClip*float3(dot(camera.right,normal)/camera.scaleX,
                     -dot(camera.up,normal)/camera.scaleY,dot(camera.forward,normal));
    plane.z += height-dot(plane.xy,jitterNdc());
    bool guard = valid && abs(height) <= camera.nearClip*(1+1/camera.scaleX+1/camera.scaleY)*length(normal);
    mediumOut.Store4(0,asuint(float4(level,height,float(guard),float(valid))));
    mediumOut.Store4(16,asuint(float4(plane,turbidity)));
    if (terrainEnabled(1024)) {
        // Field surface indices immediately follow the opaque casters.
        mediumOut.Store4(32,uint4(bounds[camera.drawCount-1].first,uint(height<0 || guard),0,0));
        mediumOut.Store(48,0);
    }
}

[shader("compute")]
[numthreads(64,1,1)]
void cullMain(uint index : SV_DispatchThreadID) {
    if (index >= camera.drawCount) return;
    if (index == 0) classifyEye();
    Bounds b = bounds[index];
    if (b.transformSlot != 0) {
        b.center = poses[b.transformSlot-1].center;
        if (b.transformSlot == 1) b.radius = poses[0].radiusOrBend;
    }
    float3 v = b.center - camera.eye;
    float z = dot(v, camera.forward);
    float2 s = float2(camera.scaleX, camera.scaleY);
    float2 xy = float2(dot(v, camera.right), dot(v, camera.up));
    bool visible = z + b.radius >= camera.nearClip && z - b.radius <= camera.farClip
        && all(abs(xy) * s <= z + b.radius * sqrt(1 + s * s));
    Command draw = { b.count, visible ? 1u : 0u, b.first, 0, 0 };
    commands[index] = draw;
}

[shader("vertex")]
Varying vertexMain(Vertex v, uint instance : SV_VulkanInstanceID) {
    Varying result;
    result.world = positionOf(v);
    result.id = v.id;
    if (v.moving <= -2) {
        RigidTransform pose = poses[uint(-v.moving-2)];
        float3 n = v.normal;
        if (v.moving < -2 && v.pivot.x > 0) {
            n.x -= n.z * 2 * max(0,pose.radiusOrBend) * v.position.x / (v.pivot.x*v.pivot.x);
            if (pose.radiusOrBend < 0) result.id |= 0x80000000u;
        }
        result.normal = rotateRigid(n,pose.rotation);
    } else result.normal = turn(v.normal, max(v.moving, 0));
    result.uv = v.uv;
    result.tangent = v.tangent;
    result.metal = v.metal;
    result.emission = v.emission;
    result.material = v.material;
    result.wetnessOrDepth = v.wetnessOrDepth;
    result.crest = 0;
    result.flowSpeed = 0;
    if (localField && v.id == 2 && terrainEnabled(1024)) {
        int2 at = int2(v.uv);
        if (terrainEnabled(8192)) {
            uint w,h;
            shoreField.GetDimensions(w,h);
            int2 corner = int2(v.pivot.xy);
            if (flipCrest(at,int2(w-1))) corner = int2(1-corner.y,corner.x);
            at += corner;
            result.world.xy = wind[0].xy+(float2(at)+.5)*wind[0].z;
        }
        displace(at, result);
        if (terrainEnabled(131072)) {
            uint w,h;
            shoreField.GetDimensions(w,h);
            float bed = shoreField[at].x;
            // A filtered height field can drape a thin second sheet over
            // the steep banks beside the ballistic one. Reject sustained
            // slopes into a lower shelf, retaining the level surface at
            // boulders and the one-sided tangent at the lip itself.
            float2 slope;
            float lowHead = bed;
            [unroll] for (int k=0; k<2; ++k) {
                int2 step = k==0 ? int2(1,0) : int2(0,1);
                slope[k] = min(abs(shoreField[max(0,at-step)].x-bed),
                               abs(shoreField[min(int(w)-1,at+step)].x-bed))/wind[0].z;
                [unroll] for (int side=-1; side<=1; side+=2) {
                    float2 q = shoreField[clamp(at+side*6*step,0,int(w)-1)].xy;
                    lowHead = min(lowHead,q.x+max(0,q.y));
                }
            }
            float shelf = terrainEnabled(1048576) ? smoothstep(.38,.83,bed-lowHead) : smoothstep(.04,.16,bed-lowHead);
            // A depth-tested tailwater surface already ends at its
            // intersection with the bank. Bed slope there is not a lip.
            bool pool = terrainEnabled(1048576) && at.x>=int(w)/2 && wind[2].y<wind[2].x;
            result.crest.z = pool ? 0 : smoothstep(.5,1.1,length(slope))*shelf;
            // Carry the aeration transition upstream of an open face.
            // Distance is interpolated per fragment, including at the last edge.
            [unroll] for (int j=1; j<=6; ++j) {
                int2 d = int2(j,0);
                float low = min(min(shoreField[max(0,at-d)].x,shoreField[min(int(w)-1,at+d)].x),
                                min(shoreField[max(0,at-d.yx)].x,shoreField[min(int(w)-1,at+d.yx)].x));
                float drop = bed-low-1.5*(j-1)*wind[0].z;
                float aeration = terrainEnabled(1048576) ? smoothstep(.55,1.2,drop) : smoothstep(.26,.55,drop);
                result.crest.x = max(result.crest.x, (7-j)/6. * aeration);
            }
        }
        // Extend the terminal half cell to meet the irregular inlet
        // apron. This does not move the simulation or the sampling point.
        if (terrainEnabled(1048576) && at.x==0)
            result.world.x -= wind[0].z*(4.5+3*field(result.world.yy*2.7).x);
        result.crest.y = result.uv.x;
        if(terrainEnabled(65536|262144)) {
            uint w,h;
            shoreField.GetDimensions(w,h);
            result.tangent = shoreField[at+int2(0,9*w)];
            result.material = shoreField[at+int2(0,10*w)];
            float4 lastChart = shoreField[at+int2(0,11*w)];
            result.uv = lastChart.xy;
            result.flowSpeed = length(lastChart.zw);
        }
    } else if (v.id == 2) {
        result.uv.y = v.position.z;
        if (terrainEnabled(16384)) result.world.z += lakeOffset(result.world.xy,v.position.z);
    } else if (localField && v.id == 9) {
        if (terrainEnabled(1u<<31) && immersion[0].y>=0 && immersion[0].z==0) {
            result.position = float4(0,0,-1,1);
            return result;
        }
        uint b = bands.Load(32)+instance*80+(v.position.x>0 ? 40 : 0);
        float4 lip = asfloat(bands.Load4(b));
        float4 section = asfloat(bands.Load4(b+16));
        // Reserve the first segment for an overlap on the upstream
        // surface. Detached parcels keep their true flight interval.
        float u = lip.w == 0 ? v.uv.x : v.position.y;
        float t = lerp(lip.w,section.z,u);
        float2 axis = section.xy*rsqrt(max(.0001,dot(section.xy,section.xy)));
        float2 side = float2(-axis.y,axis.x);
        // The transverse coordinate must not rotate with the launch velocity.
        float s = lip.x+lip.y;
        float phase = t-wind[1].z;
        float2 ripple = float2(sin(s*18+phase*13+t*7),sin(s*42-4*phase+t*23));
        float2 spread = (side*dot(ripple,float2(.009,.004))+
                        axis*dot(ripple,float2(.015,.006)))*smoothstep(.03,.31,t);
        float3 offset = float3(wind[0].xy+.5*wind[0].z,wind[0].w);
        float h = lerp(lip.z,section.w,smoothstep(0,.22,t));
        result.world = offset+float3(lip.xy+section.xy*t+spread,h-4.905*t*t);
        // The last connected columns fan out to the bank. Follow the
        // actual solid contour at this flight height, including its overhang
        // in projection. Adjacent strips share their endpoint weight.
        float2 margin = asfloat(bands.Load2(b+32));
        float2 edge = (abs(axis.x)>abs(axis.y) ? float2(0,1) : float2(1,0))*margin.x*margin.y;
        if (lip.w == 0 && v.position.y == 0) {
            uint w,hRows;
            shoreField.GetDimensions(w,hRows);
            float2 q = clamp(lip.xy/wind[0].z - 1.5*axis,0,float(w-1));
            int2 a = min(int2(q),int(w)-2);
            float head = localHead(a,frac(q),int2(w-1));
            result.world = offset+float3(q*wind[0].z,min(lip.z,head)-.004);
        }
        if (!terrainEnabled(1048576) && any(edge != 0) && lip.w == 0) {
            uint w,hRows;
            shoreField.GetDimensions(w,hRows);
            float2 outward = sign(edge);
            float weight = length(edge);
            float2 q = (result.world.xy-offset.xy)/wind[0].z;
            float2 limit = float2(w-1);
            float z = result.world.z-offset.z;
            // Interpolate the first crossing of the continuous rock profile.
            // Taper at the search radius instead of snapping to an absent hit.
            float gap = 0;
            [loop] for (int k=0; k<=40; ++k) {
                float2 test = q+outward*k;
                if (any(test<0) || any(test>limit)) break;
                float2 uv = (test+.5)/float2(w,hRows);
                float above = z-shoreField.SampleLevel(linearSampler,uv,0).x;
                if (above <= 0) {
                    float reach = k > 0 ? k-1+gap/max(1e-6,gap-above) : 0;
                    float contact = (reach+.65)*(1-smoothstep(30,40,reach));
                    // Keep the band embedded at the toe. A widening wall
                    // below the entry point must not pull the sheet back out
                    // of the solid when the receiving level fluctuates.
                    float fall = saturate(t/max(section.z,.001));
                    float toe = smoothstep(.72,1,fall);
                    float reachAtToe = max(contact, dot(lip.xy/wind[0].z-q,outward));
                    result.world.xy += outward*(lerp(contact,reachAtToe,toe)*wind[0].z*weight);
                    break;
                }
                gap = above;
            }
        }
        // The fall expands laterally as it entrains air. Fray the last
        // strips with the same launch phase on both sides of a shared vertex.
        float flutter = .04*sin(s*6+phase*21)+.018*sin(s*13+phase*38);
        // An open margin entrains air and spreads away from the core.
        // Never stretch the outermost strip all the way to a distant wall.
        if (terrainEnabled(1048576))
            result.world.xy += side*margin.x*(.13+.39*smoothstep(.04,.52,t));
        result.world.xy += side*margin.x*smoothstep(.04,.44,t)*flutter;
        if (gpuWindEnabled() && t > 0.02) {
            float3 sheetAir = sampleWindVolume(result.world).xyz;
            float freeFall = smoothstep(0.02, 0.45, t);
            float sheetDrag = (0.018 + 0.055 * abs(margin.x)) * freeFall * t;
            result.world.xy += sheetAir.xy * sheetDrag;
        }
        result.crest.x = abs(margin.x);
        result.uv = float2(s,t);
        result.material = float4(lip.xy,section.xy);
        result.normal = normalize(float3(axis*9.81*t,max(.05,length(section.xy))));
        result.tangent = float4(side,section.z,0);
    } else if (localField && v.id == 10) {
        float4 jet = asfloat(bands.Load4(48+32*instance));
        float4 speed = asfloat(bands.Load4(64+32*instance));
        float3 center = jet.xyz+float3(wind[0].xy+.5*wind[0].z,wind[0].w);
        // A sparse, expanding population of entrained aerosol travels
        // above the ballistic droplets. Both keep the impact's XY drift.
        float age = -jet.w;
        float mist = speed.w > .90 ? 1 : 0;
        center.z += mist*age*(.66+1.2*frac(speed.w*158.7));
        if (gpuWindEnabled()) {
            // Closed-form aerodynamic drag drift in the shared 3D GPU wind volume.
            // Ballistic droplets (mist==0) keep low drag; fine ~50 um aerosol mist (mist==1)
            // has short Stokes relaxation time (tau ~ 0.08 s -> dragK ~ 12 s^-1).
            float3 airVel = sampleWindVolume(center).xyz;
            float dragK = lerp(0.85, 12.0, mist);
            float ageClamped = max(0.0, age);
            float expTerm = exp(-dragK * ageClamped);
            float driftTime = max(0.0, ageClamped - (1.0 - expTerm) / dragK);
            center += airVel * driftTime;
            speed.xyz += airVel * (1.0 - expTerm);
        }
        float2 motion = float2(dot(camera.right,speed.xyz),dot(camera.up,speed.xyz));
        float2 axis = motion*rsqrt(max(1e-8,dot(motion,motion)));
        float width = lerp(.0025+.012*speed.w*speed.w,.21+.86*age,mist);
        float2 delta = axis*v.position.y*(width+.005*length(motion))
                     + float2(axis.y,-axis.x)*v.position.x*width;
        result.world = center + camera.right*delta.x + camera.up*delta.y;
        result.uv = v.position.xy;
        result.metal = jet.w;
        result.emission = speed.w;
    } else if (v.id == 8) {
        float3 center = wind[291+2*instance].xyz;
        float3 velocity = wind[292+2*instance].xyz;
        if (gpuWindEnabled()) {
            float3 airVel = sampleWindVolume(center).xyz;
            center.xy += airVel.xy * 0.04;
            velocity.xy += airVel.xy * 0.35;
        }
        float2 motion = float2(dot(camera.right,velocity),dot(camera.up,velocity));
        float speed = length(motion);
        float2 axis = speed>.001 ? motion/speed : float2(0,1);
        // Screen-facing ellipse. A 6 ms exposure extends the two ends equally.
        float2 delta = axis*v.position.y*(.009+.003*speed)
                     + float2(axis.y,-axis.x)*v.position.x*.009;
        result.world = center + camera.right*delta.x + camera.up*delta.y;
        result.uv = v.position.xy;
    }
    float3 rel = result.world - (terrainEnabled(1u<<31) ? mirrorEye() : camera.eye);
    if (terrainEnabled(1u<<31) && (camera.brushTool==1 || terrainEnabled(1024))) {
        result.position = hemispherePosition(rel,camera.brushTool==1);
        return result;
    }
    float z = dot(rel, camera.forward);
    float depth = camera.farClip * (z - camera.nearClip) / (camera.farClip - camera.nearClip);
    // Resolve coplanar decals in D32 only. World-space receiver, shadow,
    // reflection and lighting coordinates stay on the original triangles.
    if (v.id == 3 || v.id == 4) depth -= z * 0.0000006;
    result.position = float4(dot(rel, camera.right) * camera.scaleX,
                             -dot(rel, camera.up) * camera.scaleY, depth, z);
    result.position.xy += jitterNdc() * z;
    return result;
}

float grid(float2 xy) {
    float2 footprint = max(fwidth(xy), 0.0001);
    float2 distance = abs(frac(xy + 0.5) - 0.5);
    float2 lines = 1.0 - smoothstep(float2(0), footprint + 0.004, distance);
    lines *= saturate(0.012 / footprint);
    return max(lines.x, lines.y);
}

float3 calibrationGrid(float3 p, float3 n) {
    float3 base = float3(0.069, 0.13, 0.16);
    float3 weights = pow(abs(n), 4.0);
    weights /= max(0.0001, dot(weights, float3(1)));
    float major = dot(weights, float3(grid(p.yz), grid(p.zx), grid(p.xy)));
    float3 fine = p * 5.0;
    float minor = dot(weights, float3(grid(fine.yz), grid(fine.zx), grid(fine.xy)));
    float fade = 1.0 - smoothstep(3.0, 15.0, length(p));
    return base * (0.32 + 0.68 * fade) + float3(0.13,0.2,0.22) * fade * (major + 0.27 * minor);
}

#include "landscape.slang"
#include "ground_blend.slang"

#include "surface_output.slang"
#include "water.slang"

// The main view and the reflected scene share material evaluation, lighting
// and receiver bias. Only the main view samples the reflection texture.
[[vk::binding(26,0)]] Texture2D<float4> modelColor;
[[vk::binding(37,0)]] Texture2D<float4> robotMaps;

// Board-local coordinates rotate with the released piece. Filter the grain
// at the pixel footprint so the end paint stays legible at a distance.
void dressedTimber(Varying input, inout Material mat) {
    float2 p = input.uv;
    float2 pixel = max(fwidth(p),.0001);
    float seed = input.tangent.y * 7.13;
    float knot = field(p*float2(1.7,5.4) + seed).x;
    float v = p.y + .048 * knot;
    float grain = field(float2(p.x*2.7 + seed, v*37)).x;
    float ring = sin(v*153 + 3*grain) * (1-smoothstep(.011,.043,pixel.y));
    float edge = input.tangent.x - abs(p.x);
    mat.base *= .5 + .44*knot + .52*grain + .105*ring;
    // Dark worn arrises separate adjacent boards even at grazing angles.
    float arris = .22-abs(p.y);
    mat.base *= .44 + .56*smoothstep(.002,.021+pixel.y*.4,arris);
    mat.rough += .15*(grain-.5);
    float bolt = length(float2(edge-.14, abs(p.y)-.122));
    float rivet = 1-smoothstep(.021,.036+pixel.x*.4,bolt);
    mat.base = lerp(mat.base,float3(.065,.057,.048),rivet);
    mat.metal = .72*rivet;
    if (input.tangent.z > .5) {
        float band = abs(edge-.36);
        float paint = 1-smoothstep(.066,.066+pixel.x,band);
        mat.base = lerp(mat.base,float3(.97,.65,.16),paint);
        float score = abs(p.x + .042*sin(p.y*37) + .018*sin(p.y*80));
        float width = (input.id & 0x80000000u) != 0 ? .032 : .013;
        mat.base *= .18+.82*smoothstep(width,width+pixel.x,score);
    }
}

// Interpolate the same triangle diagonal as the indexed surface. Exclude
// never-wetted corners from the contact plane, even on a steep face.
float4 contact(int2 at) {
    float4 cell = shoreField.Load(int3(at,0));
    return float4(cell.z,cell.w,1,max(0,cell.y)) * (cell.w > 0 ? 1 : 0);
}

// Sample both adjacent film levels at one common world height before
// interpolating in XY. Interpolating wet/dry vertex flags first produces
// permanent triangular teeth on an otherwise smooth shoreline.
float columnFilm(int2 at, int side, float z) {
    float bed = shoreField.Load(int3(at,0)).x;
    float level = z*100-floor(bed*100)+15;
    int lo = clamp(int(floor(level)),0,30);
    int hi = lo+1;
    float a = shoreField.Load(int3(at.x,at.y+side*(1+lo/4),0))[lo%4];
    float b = shoreField.Load(int3(at.x,at.y+side*(1+hi/4),0))[hi%4];
    return lerp(a,b,saturate(level-lo))*saturate(31-level);
}

// Cubic B-spline footprint for old contact only. Current submersion
// still intersects the exact three vertices used by the water draw.
float4 filmWeights(float t) {
    float s = 1-t;
    return float4(s*s*s,4-6*t*t+3*t*t*t,4-6*s*s+3*s*s*s,t*t*t)/6;
}

float shoreFilm(float3 p, out float immersed) {
    immersed = 0;
    float4 grid = wind[0];
    float2 q = (p.xy-grid.xy)/grid.z-.5;
    uint w,h;
    shoreField.GetDimensions(w,h);
    if (terrainEnabled(2048)) h = w;
    if (any(q<0) || any(q>float2(w-1,h-1))) return 0;
    int2 a = min(int2(q),int2(w-2,h-2));
    float2 f = q-float2(a);
    if (terrainEnabled(2048)) {
        float z = p.z-grid.w-wind[1].w;
        int2 last = int2(w,h)-1;
        float current = localHead(a,f,last);
        if (terrainEnabled(131072)) {
            // Interpolating bed heights across a step creates a fictitious
            // submerged strip. Require positive local water thickness too.
            uint width,rows;
            shoreField.GetDimensions(width,rows);
            float2 uv = (q+.5)/float2(width,rows);
            float thickness = shoreField.SampleLevel(linearSampler,uv,0).y;
            current = min(current,z+max(0,thickness));
        }
        immersed = smoothstep(.003,.035,current-z);
        if (immersed == 1) return 1;
        if (terrainEnabled(1048576)) {
            // The scans overhang the field. Read film at the same world Z
            // on both sides of the contact instead of fitting a plane to it.
            float near = lerp(columnFilm(a,w,z),columnFilm(a+int2(1,0),w,z),f.x);
            float far = lerp(columnFilm(a+int2(0,1),w,z),columnFilm(a+1,w,z),f.x);
            return max(immersed,lerp(near,far,f.y));
        }
        float4 wx = filmWeights(f.x), wy = filmWeights(f.y);
        float film = 0;
        [unroll] for (int j=0; j<4; ++j)
            [unroll] for (int i=0; i<4; ++i)
                film += wx[i]*wy[j]*columnFilm(clamp(a+int2(i,j)-1,0,last),w,z);
        return max(film,immersed);
    }
    float4 history = contact(a)*(1-max(f.x,f.y)) + contact(a+1)*min(f.x,f.y)
        + contact(a+(f.x>f.y ? int2(1,0) : int2(0,1)))*abs(f.x-f.y);
    float head = history.x-(p.z-grid.w-wind[1].w)*history.z;
    // A submerged bed has no second glossy air/water interface. Keep
    // the darkening and the contact record as the free surface recedes.
    immersed = smoothstep(.003,.035,min(head,history.w));
    return head >= -.001*history.z ? history.y : 0;
}

Material surfaceMaterial<let FastReflection : bool>(
    Varying input, inout float3 n, bool frontFace, out float wet, out float rock) {
    Material mat = {input.material.rgb, input.material.a, input.metal, n, 1};
    wet = rock = 0;
    float3 dpx = ddx(input.world);
    float3 dpy = ddy(input.world);
    bool organicTerrain = groundPackEnabled() && !enabled(1) &&
                          ((input.id == 1 && (terrainEnabled(1u << 30) ||
                                              (!terrainEnabled(1048576) && terrainEnabled(1)))) ||
                           input.id == 3);
    if (input.id == 11) {
        // Tilt the bedding planes and break them at faults. Filter the
        // small outcrops by projected footprint before perturbing the normal.
        float3 w = n*n, p = input.world*.047;
        float3 a = field(p.yz), b = field(p.zx), c = field(p.xy);
        float grain = dot(w,float3(a.x,b.x,c.x));
        float3 gradient = w.x*float3(0,a.yz)+w.y*float3(b.z,0,b.y)+w.z*float3(c.yz,0);
        float band = dot(p,float3(.21,-.18,.73)) + 1.8*grain;
        float layer = field(float2(band, p.x*.32+p.y*.43)).x;
        float detail = 1-smoothstep(.18,.75,max(length(ddx(p)),length(ddy(p))));
        mat.normal = normalize(n-.55*detail*(gradient-n*dot(n,gradient)));
        mat.base = lerp(float3(.122,.101,.079),mat.base,smoothstep(.46,.93,n.z))*
                   (.53+.48*grain+.48*layer);
    } else if (organicTerrain) {
        if (FastReflection) {
            mat = reflectionGroundMaterial(
                input.world, n, dpx, dpy, input.wetnessOrDepth, terrainEnabled(1u << 30),
                input.id == 3, wet, rock);
        } else {
            float rGround;
            float groundRock;
            mat = organicGroundMaterial(
                input.world, n, dpx, dpy, input.wetnessOrDepth, terrainEnabled(1u << 30),
                wet, groundRock, rGround, input.id == 3);
            if (input.id == 3) {
                applyOrganicPath(mat, rGround, input.world, n, dpx, dpy, input.uv, wet);
            } else {
                rock = groundRock;
            }
        }
    } else if (terrainEnabled(1u<<30) && input.id==1) {
        wet = terrainEnabled(4) ? smoothstep(0,1,input.wetnessOrDepth) : 0;
        rock = 1-smoothstep(.72,.93,n.z);
        mat.base *= 1-.55*wet;
        mat.rough = lerp(mat.rough,min(mat.rough,.20),wet);
    } else if (terrainEnabled(1048576) && (input.id == 6 || input.id == 1)) {
        rock = input.id == 6 ? 1 : 0;
        if (abs(input.tangent.w)==1) {
            mat = cliffMaterial(input.uv,n,input.tangent,uint(input.metal));
        } else {
            // The bed and the banks meet on shared triangles. Pick the rock
            // projection by slope and elevation with 4K relief blending.
            float elevation = input.world.z-wind[0].w;
            float grade = smoothstep(.68,.93,n.z);
            float gravel = grade*(1-smoothstep(-.23,-.025,elevation));
            float3 w = groundTriplanarWeights(n);
            if (FastReflection) {
                float rTmp = 0.5;
                if (gravel >= 0.5) {
                    mat = sampleDominantAxis<0>(input.world, n, dpx, dpy, w, 1.32, 1.5, rTmp);
                    mat.base *= lerp(0.82, 1.08, rTmp);
                } else {
                    mat = sampleDominantAxis<1>(input.world, n, dpx, dpy, w, 3.15, 1.5, rTmp);
                    harmonizeRockLayer(mat, rTmp, input.world, n, 1.0);
                }
            } else {
                float rRock = 0.5, mRock = 1.0, rBed = 0.5, mBed = 1.0;
                bool needDisp = gravel > 0.001 && gravel < 0.999;
                if (gravel < 0.999) {
                    mat = sampleOrganicLayer<1>(
                        input.world, n, dpx, dpy, w, 3.15, true, 0.0, rRock, mRock);
                    harmonizeRockLayer(mat, rRock, input.world, n, mRock);
                }
                if (gravel > 0.001) {
                    Material bed = sampleOrganicLayer<0>(
                        input.world, n, dpx, dpy, w, 1.32, needDisp, 0.0, rBed, mBed);
                    bed.base *= mBed * lerp(0.82, 1.08, rBed);
                    if (gravel >= 0.999) {
                        mat = bed;
                    } else {
                        float wBed = reliefMix(rRock, rBed, gravel, 0.24);
                        blendMaterial(mat, bed, wBed);
                    }
                }
            }
        }
    } else if (input.id == 6) {
        if (!FastReflection) {
            mat.base = landscape(input.world, mat.normal, mat.base, 0, 0, mat.rough, rock, true);
            if (!enabled(8)) mat.normal = n;
        }
    } else if (input.id == 1) {
        if (!FastReflection) {
            if (enabled(1)) mat = groundMaterial(input.world, n);
            else if (terrainEnabled(1)) {
                wet = terrainEnabled(4) ? smoothstep(0, 1, input.wetnessOrDepth) : 0;
                float bed = smoothstep(1,1.52,input.wetnessOrDepth);
                mat.base = landscape(input.world, mat.normal, mat.base, wet, bed, mat.rough, rock);
                if (!enabled(8)) mat.normal = n;
            } else mat.base = calibrationGrid(input.world, n);
        }
    } else if (input.id == 3 || input.tangent.w < -3.5) {
        float3 p = input.world;
        float3 w = n*n;
        float broad = dot(w,float3(field(p.yz*2).x,field(p.zx*2).x,field(p.xy*2).x));
        float2 uv = abs(n.z)>.65 ? p.xy : (abs(n.x)>abs(n.y) ? p.yz : p.zx);
        float3 grit = field(uv*16 + .35*broad);
        float filterWeight = 1-smoothstep(.022,.095,length(fwidth(uv)));
        float fine = field(uv*37 + grit.x).x;
        float contrast = lerp(.5,.71*grit.x + .29*fine,filterWeight);
        mat.base *= .29 + .61*broad + .8*contrast;
        if (input.id == 3) {
            // Coarser stones still resolve in the distance.
            float fleck = field(uv*6.2 + broad).x;
            mat.base *= .65 + .57*fleck + .12*contrast;
            mat.base += float3(.19,.17,.12)*smoothstep(.72,.89,fleck+.21*(grit.x-.5));
        }
        mat.rough -= .13*contrast;
        if (enabled(8)) {
            float3 slope = float3(grit.yz,0)*(.15*filterWeight);
            mat.normal = normalize(n - slope + n*dot(n,slope));
        }
    } else if (input.tangent.w < -2.5) {
        dressedTimber(input,mat);
    } else if (input.tangent.w > 2.5) {
        // unit-07 uses vertex normals and two kinds of packed metallic-
        // roughness texture. The RGB tangent payload carries linear LEDs.
        if (enabled(256)) {
            uint maps = uint(round(input.wetnessOrDepth));
            float3 coat = robotMaps.Sample(linearSampler, input.uv).rgb;
            if ((maps & 4) != 0) mat.base *= coat.r;
            if ((maps & 1) != 0) mat.rough *= coat.g;
            if ((maps & 2) != 0) mat.rough *= coat.b;
        }
    } else if (input.tangent.w > 1.5) {
        mat.base *= modelColor.Sample(linearSampler, input.uv).rgb;
    } else if (abs(input.tangent.w) > .5) {
        mat = scanMaterial(input.uv, n, input.tangent);
    }
    if (terrainEnabled(1024) && terrainEnabled(4) &&
        (input.id == 1 || input.id == 6 || input.tangent.w < -3.5 || abs(input.tangent.w)==1)) {
        float immersed;
        float film = shoreFilm(input.world,immersed);
        if (terrainEnabled(1048576) && input.id==6) {
            // Extend the dark wet fringe above wetted neighbours on steep
            // faces, where the vertical column alone cannot see the splash.
            float2 q = (input.world.xy-wind[0].xy)/wind[0].z-.5;
            uint w,h;
            shoreField.GetDimensions(w,h);
            float spray = 0;
            [unroll] for (int j=0;j<4;++j) {
                int2 at = int2(round(q)) + int2(j<2 ? 0 : 7, j<2 ? 7 : 0)*(j%2!=0 ? 1 : -1);
                if (all(at>=0) && all(at<int(w)) && input.world.z-wind[0].w < wind[2].x+.9) {
                    float2 uv = (float2(at)+.5+(q-round(q)))/float2(w,h);
                    float2 cell = shoreField.SampleLevel(linearSampler,uv,0).xy;
                    float rise = input.world.z-wind[0].w-cell.x-cell.y;
                    if (cell.x>wind[2].x) continue;
                    spray = max(spray, smoothstep(.01,.08,cell.y)*(1-smoothstep(.04,.32,rise)));
                }
            }
            film = max(film,.94*spray);
            mat.base *= lerp(.87,.41,film);
            mat.normal = normalize(lerp(mat.normal,n,.24+.4*film));
        }
        wet = max(wet, film);
        mat.base *= 1-.64*film;
        mat.rough = lerp(mat.rough, min(mat.rough,terrainEnabled(1048576) ? .24 : .135),film*(1-immersed));
    }
    if (!frontFace) {
        n = -n;
        mat.normal = -mat.normal;
    }
    return mat;
}

float3 directLight(Varying input, Material mat, float3 n, float3 v, out float shadow) {
    shadow = sunVisibility(input.world, n);
    float3 l = camera.towardLight;
    float3 direct = directBrdf(mat,v,l);
    direct *= shadow*cloudSun(input.world);
    direct *= sunlight[9].rgb;
    // A tangent detail normal must not illuminate the back side of a solid.
    direct *= smoothstep(-.02, .04, dot(n,l));
    if (input.tangent.w > 2.5 && enabled(128)) direct += input.tangent.xyz;
    return direct + mat.base * input.emission;
}

[shader("fragment")]
float4 reflectionMain(Varying input, bool frontFace : SV_IsFrontFace,
                      out float mirrorDepth : SV_DepthGreaterEqual) : SV_Target0 {
    bool air = camera.brushTool==1;
    bool underwater = !air && immersion[0].y<0;
    float column = immersion[0].x-input.world.z;
    bool reject = air ? column>0 : (underwater ? column<0 : input.world.z<camera.mirrorLevel);
    mirrorDepth = reject ? 1 : input.position.z;
    // The depth test rejects this side of the interface. Skip its material,
    // shadow taps and caustics, especially near the opposite chart pole.
    if (reject) return 0;
    float3 n = normalize(input.normal);
    float3 delta = mirrorEye()-input.world;
    float3 v = normalize(delta);
    if (air && terrainEnabled(131072) && input.id==9) {
        if (terrainEnabled(1048576) && input.tangent.z<.24) {
            mirrorDepth = 1;
            return 0;
        }
        float3 backdrop = skyIrradiance(n)*float3(.12,.16,.17)/pi;
        return float4(sheetSurface(input,v,backdrop).direct.rgb,2);
    }
    float wet, rock, shadow;
    Material mat = surfaceMaterial<true>(input, n, frontFace, wet, rock);
    float3 direct = directLight(input, mat, n, v, shadow);
    float3 ambient = indirectBrdf(mat,input.world,v)*mat.ao;
    if (!underwater) return float4(direct+ambient,1);
    Background hit = (Background)0;
    hit.hit = input.world;
    hit.column = max(0,column);
    float gain = causticGain(hit,terrainEnabled(1024) ? 1 :
                             saturate(length(sampleWindVolume(float3(input.world.xy,immersion[0].x+.3)).xy)*.37),
                             length(fwidth(input.world)));
    float airCos = camera.towardLight.z;
    float sunPath = hit.column*1.333/sqrt(1.333*1.333-1+airCos*airCos);
    direct *= (1+gain)*exp(-waterExtinction(immersion[1].w)*sunPath);
    // Only the path from the mirror plane to the hit belongs here.
    // The eye-to-interface segment is integrated by composeMain.
    return float4(waterPath(direct+ambient,hit.column/max(v.z,.0001)),length(delta));
}

[shader("fragment")]
Output pixelMain(Varying input, bool frontFace : SV_IsFrontFace) {
    float3 n = normalize(input.normal);
    float3 v = normalize(camera.eye - input.world);
    float wet, rock, shadow;
    Material mat = surfaceMaterial<false>(input, n, frontFace, wet, rock);
    float3 direct = directLight(input, mat, n, v, shadow);
    if (nearHeight(uint2(input.position.xy))<0 && terrainEnabled(128)) {
        Background bed = (Background)0;
        bed.hit = input.world;
        bed.column = max(0,immersion[0].x-input.world.z);
        direct *= 1+causticGain(bed,terrainEnabled(1024) ? 1 :
                                saturate(length(sampleWindVolume(float3(input.world.xy,immersion[0].x+.3)).xy)*.37),
                                length(fwidth(input.world)));
    }
    // A submerged mineral surface sees diffuse water radiance, not the
    // air-side sky lobe of a wet coating. In particular a grazing normal
    // map texel cannot look directly into the sky through the pool.
    bool submerged = terrainEnabled(1048576) && (input.id==1 || input.id==6) &&
                     nearHeight(uint2(input.position.xy))<0;
    float3 indirect = submerged ? mat.base*skyIrradiance(mat.normal)/pi :
                                  indirectBrdf(mat,input.world,v);
    if (terrainEnabled(1048576) && input.id==6 && wet>0 && nearHeight(uint2(input.position.xy))>=0) {
        float3 r = reflect(-v,mat.normal);
        float sky = smoothstep(-.17,.54,r.z);
        direct += sky*wet*fresnel(float3(.043),saturate(dot(mat.normal,v)))*
                  skyIrradiance(zenith)/pi;
    }
    if (input.id == 1 && (!terrainEnabled(512) || input.wetnessOrDepth <= 1))
        brushRing(input.world, direct, indirect);
    Output o;
    o.direct = float4(direct, 1);
    o.id = input.id;
    // Fixed surface IDs have no placement bits. Keep the two UNORM masks in
    // this sample-zero integer target, independent of geometry, AO and HDR.
    if (terrainEnabled(1) && (input.id == 1 || input.id == 6)) {
        o.id |= uint(round(saturate(wet) * 255)) << 8;
        if (terrainEnabled(2)) o.id |= uint(round(saturate(rock) * 255)) << 16;
    }
    o.albedoRoughness = float4(srgb(mat.base), mat.rough);
    o.normals = float4(mat.normal * .5 + .5, mat.ao);
    o.geometry = float4(n * .5 + .5, shadow);
    o.indirect = float4(indirect, mat.metal);
    return o;
}
