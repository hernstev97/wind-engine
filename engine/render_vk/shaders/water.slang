// Full-resolution linear opaque lighting, resolved before drawing the lake.
// MIN depth covers every sample that can contribute to the resolved color.
[[vk::binding(68,0)]] Texture2D<float4> airView;
[[vk::binding(24,0)]] Texture2D<float4> mirror;
[[vk::binding(33,0)]] Texture2D<float4> bedDirect;
[[vk::binding(34,0)]] Texture2D<float4> bedIndirect;
[[vk::binding(35,0)]] Texture2D<float> bedDepth;

bool fieldEnabled(uint flag) { return localField && terrainEnabled(flag); }

static const float waterF0 = .02037; // Air to fresh water, IOR 1.333.
static const float3 zenith = float3(0,0,1);

// Keep the phase axes attached to the prevailing flow. Local gusts and
// terrain/rock wind-shadow shelter modulate wave slope & crosswind spread
// directly from the shared 3D GPU wind volume.
float3 ripple(float3 world, float pixel, float shore, out float strength) {
    float4 windSample = sampleWindVolume(float3(world.xy, world.z + 0.30));
    float2 breeze = windSample.xy;
    strength = saturate(length(breeze) * .37);
    if (strength == 0 || !enabled(8)) return zenith;
    float2 prev = gpuWindPrevailing();
    float prevLen = length(prev);
    float2 axis = prevLen > 1e-4 ? prev / prevLen : normalize(breeze);
    float2 side = float2(-axis.y, axis.x);
    float2 p = float2(dot(world.xy, axis), dot(world.xy, side));
    float t = gpuWindTime();
    float across = dot(breeze, side);
    float2 swell = float2(sin(dot(p, float2(4.1, 1.3)) - 6.5 * t),
                          sin(dot(p, float2(6.6, -3.9)) - 8.7 * t));
    float2 q = p + .039 * swell;
    float4 crest = sin(float4(dot(q, float2(13.7, 4.2)), dot(q, float2(21.2, -7.3)),
                              dot(q, float2(27.5, 17.4)), dot(q, float2(43.6, -4.8))) -
                       t * float4(11.9, 14.8, 17.9, 20.8));
    float2 slope = .016 * swell + float2(dot(crest, float4(.029, .033, .02, .025)),
                                         dot(crest, float4(.009, -.012, .013, -.003)))
                          * (1 - smoothstep(.03, .095, pixel));
    float2 r = q + .013 * crest.xw;
    float2 capillary = field(r * float2(14, 6) - float2(4.7 * t, .21 * t)).yz;
    slope += float2(.046, .025) * capillary * (1 - smoothstep(.009, .051, pixel));
    slope.y += across * slope.x * .31;
    slope *= strength * shore * (1 - smoothstep(.11, .38, pixel));
    return normalize(float3(-axis * slope.x - side * slope.y, 1));
}

float viewZ(float d) {
    return camera.nearClip * camera.farClip / (camera.farClip-d*(camera.farClip-camera.nearClip));
}

// A foreground sample at any of the four taps poisons a filtered lookup.
// Use the ray at each tap's upper edge, not the current pixel's surface Z.
// A downward ray at that edge crosses the plane last. Even the nearest
// opaque sample must already be under water there. Reject clear depth.
bool below(int2 tap, float level) {
    float z = bedDepth[tap];
    float3 ray = rayAt(tap) + camera.up/(camera.scaleY*imageSize().y);
    float3 hit = camera.eye + ray*viewZ(z);
    if (z >= 1 || ray.z >= 0) return false;
    if (fieldEnabled(1024)) {
        float4 grid = wind[0];
        float2 q = (hit.xy-grid.xy)/grid.z-.5;
        uint w,h;
        shoreField.GetDimensions(w,h);
        if (fieldEnabled(2048)) h = w;
        if (any(q<0) || any(q>float2(w-1,h-1))) return false;
        int2 a = min(int2(q),int2(w,h)-2);
        float2 f = q-float2(a);
        int2 last = int2(w,h)-1;
        level = grid.w + localHead(a,f,last);
    } else if (terrainEnabled(16384)) level += lakeOffset(hit.xy,level);
    return hit.z < level - .002;
}

struct Background {
    float3 direct, indirect, hit;
    float path, column;
    int2 offset;
    bool refracted, blocked;
};

Background throughSurface(Varying input, float3 n) {
    int2 at = int2(input.position.xy);
    float3 ray = rayAt(at);
    float z = viewZ(bedDepth[at]);
    float surfaceZ = dot(input.world - camera.eye, camera.forward);
    float column = max(0, input.world.z - camera.eye.z - ray.z*z);
    float shore = smoothstep(.01,terrainEnabled(4096) ? .06 : .19,min(input.wetnessOrDepth,column));
    float2 tilt = float2(dot(-n.xy,camera.right.xy),dot(n.xy,camera.forward.xy));
    float2 shift = tilt * (.165 * imageSize().y * camera.scaleY * shore)
                         * min(.53, column/max(.1,surfaceZ));
    shift = clamp(shift, -14, 14);
    int2 base = at + int2(floor(shift));
    float level = fieldEnabled(1024) ? input.world.z : input.uv.y;
    bool requested = terrainEnabled(32) && dot(shift,shift) > .0001;
    bool use = false;
    if (requested && all(base >= 0) && all(base+1 < int2(imageSize()))) {
        use = below(base,level) && below(base+int2(1,0),level)
           && below(base+int2(0,1),level) && below(base+1,level);
    }
    Background b;
    b.blocked = requested && !use;
    b.refracted = use;
    b.offset = requested ? base-at : int2(0);
    if (use) {
        // Explicit bilinear weights use exactly the four validated texels.
        float2 w = frac(shift);
        int2 x = base + int2(1,0), y = base + int2(0,1);
        b.direct = lerp(lerp(bedDirect[base].rgb,bedDirect[x].rgb,w.x),
                        lerp(bedDirect[y].rgb,bedDirect[base+1].rgb,w.x),w.y);
        b.indirect = lerp(lerp(bedIndirect[base].rgb,bedIndirect[x].rgb,w.x),
                          lerp(bedIndirect[y].rgb,bedIndirect[base+1].rgb,w.x),w.y);
        z = lerp(lerp(viewZ(bedDepth[base]),viewZ(bedDepth[x]),w.x),
                 lerp(viewZ(bedDepth[y]),viewZ(bedDepth[base+1]),w.x),w.y);
        ray += 2*(shift.x*camera.right/camera.scaleX/imageSize().x -
                  shift.y*camera.up/camera.scaleY/imageSize().y);
    } else {
        b.direct = bedDirect[at].rgb;
        b.indirect = bedIndirect[at].rgb;
    }
    b.hit = camera.eye + ray*z;
    b.column = max(0,input.world.z-b.hit.z);
    b.path = b.column > 0 ? distance(b.hit,input.world) : 0;
    return b;
}

float2 projectDirection(float3 d) {
    return float2(camera.scaleX*dot(d,camera.right),-camera.scaleY*dot(d,camera.up))
         / max(.0001,dot(d,camera.forward));
}

// Air has its own visibility from the waterline. A submerged foreground
// object cannot punch holes in the far bank, and a ray leaving the main
// frustum still sees the same bank. Alpha is coverage over a clear target.
float3 throughAir(float3 direction, out bool solid, out bool sheet) {
    // A sloping facet can transmit a ray below the global horizon.
    // Keep its azimuth and sample the last fully covered shoreline
    // footprint, inside the rim of the finite stereographic chart.
    float2 q = float2(direction.x,-direction.y)/max(.001,1+direction.z);
    // Coarser channel walls span larger chords than the pond grid.
    float radius = fieldEnabled(1024) ? .95 : .985;
    q *= min(1,radius*rsqrt(max(1.e-8,dot(q,q))));
    float4 hit = airView.SampleLevel(linearSampler,.5+.5*q,0);
    solid = hit.a>.5;
    // Coverage is one on opaque land, two on the moving sheet. Keep
    // its provenance in the optical readback, not in the primary ID.
    sheet = hit.a>1.5;
    return hit.rgb+(1-saturate(hit.a))*atmosphere(direction);
}

// Alpha in the reverse mirror is the distance from the virtual eye to
// the shaded hit. Correct parallax at the actual facet before sampling.
float3 reflectedBed(float3 p, float3 reflected, out bool found) {
    found = false;
    float3 fog = waterScatter();
    if (!terrainEnabled(8)) return fog;
    float3 delta = p-camera.eye;
    if (fieldEnabled(1024)) {
        // A ray reflected uphill by one facet meets the underside of
        // the next crest. Fold its vertical component back at the mean
        // tangent. An angular footprint regularizes grazing directions.
        reflected.z = -sqrt(reflected.z*reflected.z+.0225);
        float2 uv = .5+.5*reflected.xy/(length(reflected)-reflected.z);
        float4 bed = mirror.SampleLevel(linearSampler,uv,0);
        found = bed.a>0;
        return found ? bed.rgb : fog;
    }
    delta.z = 2*immersion[0].x-p.z-camera.eye.z;
    reflected.z = -reflected.z;
    float scale = wind[806].x;
    float2 uv = .5+.5*(scale*projectDirection(delta)+jitterNdc());
    float distanceM = mirror.SampleLevel(linearSampler,saturate(uv),0).a;
    float3 target = delta+reflected*max(.001,distanceM-length(delta));
    float2 sampleUV = .5+.5*(scale*projectDirection(target)+jitterNdc());
    if (any(sampleUV<=0) || any(sampleUV>=1)) return fog;
    float4 hit = mirror.SampleLevel(linearSampler,sampleUV,0);
    found = hit.a>0;
    return found ? hit.rgb : fog;
}

// A nearby wave can fill hundreds of pixels. Differentiate the cubic
// B-spline of the simulated head so that the reflected ray has no crease
// at a triangle edge. Keep the one-sided mesh slope at a bank or a drop.
float4 waveWeights(float t, out float4 derivative) {
    float u = 1-t;
    derivative = .5*float4(-u*u,3*t*t-4*t,4*u-3*u*u,t*t);
    return float4(u*u*u,4-6*t*t+3*t*t*t,4-6*u*u+3*u*u*u,t*t*t)/6;
}

float3 channelNormal(float3 p, float3 meshNormal) {
    uint w,h;
    shoreField.GetDimensions(w,h);
    if (terrainEnabled(2048)) h = w;
    float2 g = (p.xy-wind[0].xy)/wind[0].z-.5;
    // The raw spline includes steep contact deposits above the pool.
    // Its bounded surface already supplies the matching tangent.
    if (terrainEnabled(1048576) && wind[2].y<wind[2].x && g.x>=float(w/2)-.5)
        return meshNormal;
    float4 dx,dy;
    float4 wx = waveWeights(frac(g.x),dx);
    float4 wy = waveWeights(frac(g.y),dy);
    float2 slope = 0;
    float support = 0;
    [unroll] for (int j=0; j<4; ++j) {
        [unroll] for (int i=0; i<4; ++i) {
            float2 s = surfaceSample(int2(floor(g))+int2(i,j)-1,int2(w,h)-1);
            float dz = s.x-(p.z-wind[0].w);
            float valid = s.y*(1-smoothstep(.15,.22,abs(dz)));
            slope += float2(dx[i]*wy[j],wx[i]*dy[j])*dz*valid;
            support += wx[i]*wy[j]*valid;
        }
    }
    float3 smoothNormal = normalize(float3(-slope,wind[0].z));
    return normalize(lerp(meshNormal,smoothNormal,smoothstep(.94,1,support)));
}

Output underside(Varying input, float3 n, float3 geometric, float3 incidentRay) {
    const float eta = 1.333;
    float ci = saturate(dot(incidentRay,n));
    float k = 1-eta*eta*(1-ci*ci);
    float F = 1;
    float3 air = 0;
    bool solid = false, found = false, sheet = false;
    if (k>0) {
        float ct = sqrt(k);
        // Unpolarized dielectric Fresnel for a water-to-air traversal.
        float rs = (eta*ci-ct)/(eta*ci+ct);
        float rp = (ci-eta*ct)/(ci+eta*ct);
        F = .5*(rs*rs+rp*rp);
        float3 exitRay = eta*incidentRay+(ct-eta*ci)*n;
        air = throughAir(terrainEnabled(32) ? exitRay : incidentRay,solid,sheet);
    }
    float3 bed = reflectedBed(input.world,reflect(incidentRay,n),found);
    Output o = (Output)0;
    o.direct = float4(lerp(air,bed,F),1);
    o.normals = float4(.5-.5*n,1);
    o.geometry = float4(.5-.5*geometric,1);
    o.albedoRoughness = float4(srgb(input.material.rgb),.082);
    // The local river reserves red for visible surface foam, even when
    // looking out of the pool. The underside has no froth contribution.
    if (fieldEnabled(65536|262144)) o.albedoRoughness.r = 0;
    // F, air-solid hit, underside, non-zero transmission and mirror hit.
    o.id = 0x82u | (uint(round(255*F))<<8) | (uint(sheet)<<24) | (uint(solid)<<25)
         | (1u<<26) | (uint(k>0)<<27) | (uint(found)<<31);
    return o;
}

float3 reflectedLake(Varying input, float3 n, float3 v, out float reflected) {
    reflected = 0;
    float3 dir = reflect(-v,n);
    float3 sky = enabled(4) ? horizon(dir) : 0;
    // Near a steep crest, the reflected footprint straddles the horizon.
    // Filter the sky/ground transition over the changing reflected cone.
    if (fieldEnabled(1024) && enabled(4)) {
        float spread = .16 + .52*(fieldEnabled(65536|262144) ? .65 : input.uv.x);
        sky = lerp(sunlight[10].rgb,upperSky(dir),smoothstep(-spread,spread,dir.z));
    }
    if (fieldEnabled(1024) || !terrainEnabled(8) || !enabled(32) || abs(input.uv.y-camera.mirrorLevel)>.0005) return sky;
    float2 uv = input.position.xy / float2(imageSize());
    float2 tilt = float2(dot(n.xy,camera.right.xy),dot(n.xy,camera.forward.xy));
    if (terrainEnabled(32768)) {
        // Near a floating sphere the reflected ray has almost no travel
        // before hitting the hull. Fade the planar far-field offset over
        // its footprint, including the mirror image at grazing incidence.
        float3 delta = poses[0].center - input.world;
        float radius = poses[0].radiusOrBend;
        float3 flatRay = reflect(-v,zenith);
        float travel = max(0,dot(delta,flatRay));
        float lateral = length(delta-travel*flatRay);
        float close = 1-smoothstep(radius,3*radius,travel);
        tilt *= 1-close*(1-smoothstep(1.25*radius,2.4*radius,lateral));
    }
    // The projected lake scissor includes this maximum excursion.
    uv += clamp(tilt,-.35,.35) * float2(.18,.36);
    // Overscan preserves real reflected geometry at all four screen edges.
    uv = .5 + (uv-.5)*wind[0].w;
    float2 edge = 1.0 / float2(imageSize());
    float2 fade = smoothstep(edge,edge+.028,min(uv,1-uv));
    float4 hit = mirror.SampleLevel(linearSampler,clamp(uv,edge,1-edge),0);
    // Radiance is already premultiplied by coverage over the clear mirror.
    // Missing projection, clipped rays and sky samples all see the same LUT.
    reflected = hit.a * fade.x * fade.y;
    return sky*(1-reflected) + hit.rgb*fade.x*fade.y;
}

// Project the sun into the water with Snell's law. Advect two crossing
// families of curved focal lines, attenuating their contrast with depth.
float causticGain(Background bed, float strength, float pixel) {
    float elevation = camera.towardLight.z;
    if (!terrainEnabled(128) || strength == 0 || elevation <= 0) return 0;
    float2 direction = camera.towardLight.xy / sqrt(1.333*1.333-1+elevation*elevation);
    float2 p = (bed.hit.xy + bed.column*direction)*3.13;
    float t = fieldEnabled(2048) ? wind[1].z : wind[0].z;
    float2 drift = fieldEnabled(2048) ? float2(t,0) : wind[0].xy*t;
    float2 q = rotatePlane(p) + .27*sin(p.yx*2.7 + float2(1.5,-1.62)*t);
    float modulate = field(.67*q-.16*drift).x;
    q += .094*sin(q.yx*6.2 + float2(-1.83,2.4)*t);
    float front = fracture(q-.32*rotatePlane(drift));
    float back = fracture(1.73*q.yx + .27*drift);
    float main = 1-smoothstep(.008,.127+pixel,front);
    float branch = 1-smoothstep(.001,.117+pixel,back);
    float focus = main*(.26+modulate) + .6*branch*(1-modulate) + .38*main*branch;
    return (focus-.171) * (1-smoothstep(.018,.068,pixel)) * strength *
           smoothstep(.03,.18,bed.column)*exp(-1.28*bed.column)*smoothstep(.04,.44,elevation);
}

// A common, world-space scattering layer straddles the crest. Its optical
// depth replaces the bed contribution before the refracted ray can jump
// from the shallow head to the pool. Both primitives evaluate the same
// wave slope, reflected sky and entrained air at their shared edge.
float crestLayer(float3 world, float blend, inout float3 direct, inout float3 indirect,
                inout float3 n, inout float3 geometric, inout float4 material) {
    float2 q = world.xy;
    float t = wind[1].z;
    float3 swell = field(q*7-t*float2(6,1));
    float3 curl = field(q*18+swell.yz*.46-t*float2(14,2));
    float3 lace = field(q*54+curl.yz*.68-t*float2(23,3));
    float3 normal = normalize(float3(.13*swell.yz+.08*curl.yz+.035*lace.yz,1));
    float3 v = normalize(camera.eye-world);
    float3 env = horizon(reflect(-v,normal));
    float3 light = skyIrradiance(normal)+sunlight[9].rgb*saturate(dot(normal,camera.towardLight))
                 * sunVisibility(world,zenith)*cloudSun(world);
    float3 body = lerp(float3(.038,.087,.094)*light/pi,env,
                       fresnel(float3(waterF0),dot(normal,v)).x);
    float air = smoothstep(.19,.81,.45*swell.x+.35*curl.x+.2*lace.x);
    blend = saturate(blend);
    float opacity = smoothstep(0,1,blend+(curl.x-.5)*blend*(1-blend));
    direct = lerp(direct,lerp(body,float3(.72,.83,.85)*light/pi,air),opacity);
    material = lerp(material,float4(lerp(float3(.055,.13,.14),float3(.72,.83,.85),air),
                                    .15+.45*air),opacity);
    indirect *= 1-opacity;
    n = normalize(lerp(n,normal,opacity));
    geometric = normalize(lerp(geometric,zenith,opacity));
    return opacity;
}

// Single-sample overlay. Reserve the existing lighting scratch image for
// the last contributing parcel's view depth until composeMain consumes it.
struct Mist {
    float4 direct : SV_Target0;
    float4 depth : SV_Target1;
};

[shader("fragment")]
Mist mistMain(Varying input, out uint mask : SV_Coverage) {
    mask = 0xffffffffu;
    float r2 = dot(input.uv,input.uv);
    float coverage = saturate(1-r2);
    float age = -input.metal;
    float mist = input.emission > .90 ? 1 : 0;
    float gap = viewZ(bedDepth[int2(input.position.xy)])-dot(input.world-camera.eye,camera.forward);
    float soft = smoothstep(0,lerp(.018,.28,mist),gap);
    float opacity = lerp(.29,.0065,mist)*coverage*coverage*soft*
                    smoothstep(0,.045,age)*(1-smoothstep(.13,.46,age));
    if (mist>0) {
        float2 q = input.world.xy+input.world.z*float2(.7,1.3);
        float2 drift = gpuWindEnabled() ? sampleWindVolume(input.world).xy * 0.45 : float2(0.0);
        float3 billow = field(q*4.6-(float2(.6,2.1)+drift)*wind[1].z);
        float cloud = field(q*17+billow.yz*.72-(float2(2.4,6.1)+drift*2.0)*wind[1].z).x;
        opacity *= .28+1.23*smoothstep(.22,.78,.62*billow.x+.38*cloud);
    }
    // Fade to zero before dropping the sample. A hard opacity cutoff
    // draws the outline of each near-camera billboard in backlight.
    opacity *= smoothstep(.0007,.00155,opacity);
    if (opacity<.00001) { mask=0; return (Mist)0; }
    float3 beam = sunlight[9].rgb*cloudSun(input.world);
    float3 light = skyIrradiance(zenith)+beam*saturate(camera.towardLight.z);
    Mist o;
    float3 scatter = float3(.64,.77,.8)*light/pi;
    if (terrainEnabled(1u<<25)) {
        // Evaluate at the droplet, before the hardware depth test and
        // source-alpha blend. Use the same soft bed intersection as mist.
        float mu = dot(normalize(input.world-camera.eye),camera.towardLight);
        scatter += beam*coarseVisibility(input.world)*phaseHG(mu,.53)*lerp(1.1,2.1,mist);
    }
    o.direct = float4(scatter,opacity);
    uint z = asuint(dot(input.world-camera.eye,camera.forward));
    o.depth = float4((z >> uint4(0,8,16,24)) & 255u)/255;
    return o;
}

// The main view and the refracted air chart shade identical moving strips.
// Only the main view can read the opaque snapshot behind the curtain.
Output sheetSurface(Varying input, float3 v, float3 wall) {
    float t = input.uv.y;
    // Across overlapping strips, carry the rolling foam in a common
    // transverse frame. The launch clock still accelerates with gravity.
    float2 launch = wind[0].xy+.5*wind[0].z;
    float2 local = input.world.xy-launch;
    float2 f = float2(local.y+.09*local.x,t-wind[1].z);
    // t is the reconstructed flight time. Constant phase travels
    // with the launch velocity and accelerates by g along the sheet.
    float3 plume = field(f*float2(3.2,2.4));
    float3 warp = field(f*float2(8,5)+.37*plume.yz);
    float3 tumble = field(rotatePlane(f*float2(9,17))+.41*warp.yz);
    float2 ribbon = f+float2(.038,.019)*plume.yz+.015*warp.yz+.009*tumble.yz;
    float2 crossflow = float2(input.world.x+input.world.y,input.world.z);
    float3 eddy = field(crossflow*float2(8,5)+float2(0,wind[1].z*6));
    ribbon.x += .032*eddy.y*smoothstep(.03,.46,t);
    float3 cord = field(ribbon*float2(18,6));
    float3 thread = field(ribbon*float2(78,13)+.67*cord.x);
    float3 lace = field(ribbon*float2(187,21)+thread.x);
    float impact = smoothstep(input.tangent.z-.21,input.tangent.z,t+.14*(eddy.x-.5));
    float fall = smoothstep(.015,.38,t+.1*(warp.x-.5));
    float3 lateral = float3(input.tangent.xy,0);
    float3 n = normalize(input.normal + lateral*(.17*warp.y+.12*cord.y+.07*thread.y));
    float back = pow(saturate(dot(-v,camera.towardLight)),4);
    float3 beam = sunlight[9].rgb*cloudSun(input.world);
    float3 light = skyIrradiance(n)+beam*(.43+.4*saturate(dot(n,camera.towardLight))+.32*back);
    float3 sky = horizon(reflect(-v,n));
    float fresnelWeight = .05+.72*pow(1-saturate(dot(v,n)),5);
    // The top of the opaque snapshot still sees the upstream gravel.
    // Transition through deep, aerated water before revealing the cliff.
    float entry = smoothstep(.11,.34,t+.065*(warp.x-.5));
    float3 deep = light*float3(.13,.21,.23)/pi;
    float3 transmitted = lerp(deep,wall,entry);
    float3 glass = lerp(transmitted*float3(.72,.86,.89)+float3(.011,.02,.023)*light/pi,sky,fresnelWeight);
    float core = smoothstep(.30,.73,.58*plume.x+.42*warp.x);
    float filament = smoothstep(.27,.75,.49*cord.x+.35*thread.x+.16*lace.x);
    float3 spray = field(crossflow*float2(46,27)+.6*eddy.yz+float2(0,wind[1].z*14));
    float secondary = field(float2(f.x*32+eddy.x, f.y*9+spray.x)).x;
    float3 atom = field(crossflow*float2(93,56)+spray.yz*.54+float2(0,wind[1].z*19));
    float scatter = .31*eddy.x+.37*spray.x+.32*atom.x;
    float3 spindrift = field(float2(f.x*13+2*plume.x,f.y*7)+spray.yz*.19);
    float cloud = field(crossflow*float2(23,16)+.54*spindrift.yz+float2(0,wind[1].z*10)).x;
    float fringe = smoothstep(.12,1,input.crest.x+.28*(plume.x-.5)+.2*(cloud-.5));
    float edge = 1-fringe*smoothstep(.012,.14,t);
    float holes = smoothstep(.24,.69,.34*core+.24*filament+.26*scatter+.16*cloud);
    float dissolve = edge*(1-smoothstep(.82,1.,input.crest.x));
    // A short front can thin a free fringe. Inside the connected sheet
    // it limits the strip length, not coverage over the opaque snapshot.
    dissolve *= lerp(1.,smoothstep(.24,.54,input.tangent.z),input.crest.x);
    filament = smoothstep(.23,.89,filament*.66+.34*spray.x);
    float depth = (.04+.96*holes)*(.015+core*.78+filament*.68+.26*secondary)*(.13+.87*fall);
    float density = 1-exp(-depth-.56*impact);
    float3 bubbles = float3(.78,.89,.92)*light*(.28+.28*thread.x+.18*lace.x+.53*scatter)/pi;
    float veil = smoothstep(.25,.78,.34*scatter+.34*spindrift.x+.32*cloud)*fall;
    float3 front = field(rotatePlane(f*float2(5.3,18))+.53*plume.yz+.29*tumble.yz);
    float pockets = smoothstep(.29,.76,.53*front.x+.31*tumble.x+.16*cloud);
    float3 floc = normalize(n+.46*float3(lateral.xy*front.y,front.z));
    bubbles *= .8+.36*saturate(dot(floc,camera.towardLight))+.23*pockets;
    float3 shade = lerp(glass,bubbles,saturate(density+.59*fall*(pockets-.16)));
    shade = lerp(shade,light*float3(.68,.75,.77)/pi,veil*(.26+.27*impact));

    // Diffuse spray at the receiving surface follows every landing
    // strip, including impacts partly occluded by the far bank.
    float boil = smoothstep(.54,.97,t/max(input.tangent.z,.01)+.18*(cloud-.5));
    shade = lerp(shade,light*float3(.65,.74,.77)/pi,boil*(.22+.42*scatter));
    float3 geometric = n;
    float3 indirect = 0;
    float4 material = float4(lerp(float3(.055,.13,.14),float3(.75,.89,.92),density),.13+.47*density);
    if(t<.18) crestLayer(input.world,(.18-t)/.145,shade,indirect,n,geometric,material);
    Output o = (Output)0;
    // Fade all radiance, including the impact veil, at the free edge.
    float alpha = smoothstep(.0,.87,dissolve);
    // Keep the last strip optically connected across a moving impact.
    alpha = lerp(alpha,1.,1-smoothstep(.03,.25,t));
    o.direct = float4(lerp(wall,shade,alpha),1);
    o.normals = float4(.5+.5*n,1);
    o.geometry = float4(.5+.5*geometric,1);
    o.albedoRoughness = material;
    o.id = 9;
    return o;
}

[shader("fragment")]
Output waterMain(Varying input, out uint mask : SV_Coverage) {
    mask = 0xffffffffu;
    if (localField && input.id==9) {
        // The airborne sheet extends into the receiving pool to seal the
        // contact from above. Below the interface it must not occlude the
        // underside or bypass its refraction and total internal reflection.
        if (nearHeight(uint2(input.position.xy))<0) { mask=0; return (Output)0; }
        // A short hop at a scan is already covered by the reconstructed
        // run-up. Avoid stretching an entire crest across a sub-cell step.
        if (terrainEnabled(1048576) && input.tangent.z<.24) { mask=0; return (Output)0; }
        int2 at = int2(input.position.xy);
        float3 wall = bedDirect[at].rgb+bedIndirect[at].rgb;
        return sheetSurface(input,normalize(camera.eye-input.world),wall);
    }
    if (input.id == 8) {
        float r2 = dot(input.uv,input.uv);
        if (r2>1) { mask = 0; return (Output)0; }
        float3 normal = normalize(camera.right*input.uv.x + camera.up*input.uv.y
                                  - camera.forward*sqrt(saturate(1-r2)));
        float glint = pow(saturate(dot(normal,normalize(camera.towardLight-camera.forward))),12);
        Output drop = (Output)0;
        drop.direct = float4(float3(.33,.56,.67)*(.55+1.6*r2) + sunlight[9].rgb*cloudSun(input.world)*(.08+glint),1);
        drop.normals = drop.geometry = float4(.5*normal+.5,1);
        drop.albedoRoughness = float4(.73,.88,.95,.08);
        drop.id = 8;
        return drop;
    }
    float3 v = normalize(camera.eye-input.world);
    float pixel = max(length(ddx(input.world)),length(ddy(input.world)));
    float strength, coverage;
    // A centimetre-scale run-up already has an air/water interface.
    // Fade its reflection only within the thin wet/dry transition.
    float shore = smoothstep(0,fieldEnabled(1024) ? .018 :
                               (terrainEnabled(4096) ? .06 : .14),input.wetnessOrDepth);
    float3 n, geometric = zenith;
    bool disturbed = false;
    float convergence = 0;
    float froth = 0, sediment = 0;
    float bend = input.uv.x;
    if (fieldEnabled(1024)) {
        float3 face = cross(ddy(input.world),ddx(input.world));
        geometric = normalize(face.z < 0 ? -face : face);
        n = normalize(input.normal);
        if (nearHeight(uint2(input.position.xy))<0) n = channelNormal(input.world,n);
        strength = 0;
        // The surface mesh cannot represent two levels at one XY.
        // Cut the bridging triangle at a discontinuity. Only the live
        // ballistics should cover the air gap below the crest.
        if (terrainEnabled(131072)) {
            // Clip against opaque depth at the fragment, never a nearest-cell
            // flag. Only the boundary pixel needs partial optical coverage.
            float gap = viewZ(bedDepth[int2(input.position.xy)])
                      - dot(input.world-camera.eye,camera.forward);
            // Depth derivatives across a waterfall include the full
            // drop. Only the local fraction of a cell represents coverage.
            float width = clamp(fwidth(gap),.001,.5*wind[0].z);
            shore *= smoothstep(0,width,gap);
            // Interpolate support across the triangle. A fragment
            // rejected here reveals the depth-tested sheet or rock,
            // never an opaque snapshot pasted over falling water.
            if (nearHeight(uint2(input.position.xy))>=0 &&
                (gap <= .0005 || geometric.z < .15 || input.crest.z > .35)) {
                mask = 0;
                return (Output)0;
            }
        }
        if (input.wetnessOrDepth <= (terrainEnabled(1048576) ? .012 : 0) &&
            nearHeight(uint2(input.position.xy))>=0) {
            mask = 0;
            return (Output)0;
        }
        if (terrainEnabled(65536|262144)) {
            bend = input.crest.y;
            sediment = wind[1].y*(terrainEnabled(524288) ? 1 : input.tangent.z);
            if(terrainEnabled(65536)) {
                float2 offset[3] = {input.material.xy,input.material.zw,input.uv};
                // Each chart starts a new material neighbourhood when its
                // weight vanishes. No shared tile reappears after a reset.
                float3 noise = 0;
                float web = 0, pores = 0, grain = 0;
                float speed = input.flowSpeed;
                float2 base = input.world.xy;
                float2 dx = ddx(base), dy = ddy(base);
                float det = max(1e-10,abs(dx.x*dy.y-dx.y*dy.x));
                float2 bend = field(4.1*rotatePlane(base)+.36*wind[1].z).zy*float2(.021,-.021);
                [unroll] for(int k=0;k<3;++k) {
                    float clock = (round(wind[1].z*60)-5*k)/15.;
                    float age = frac(clock);
                    float w = (1-cos(2*pi*age))/3;
                    float2 seed = randomCell(int2(int(floor(clock)),k+31));
                    float2 uv = base+offset[k];
                    // Limit fine-scale power where the Lagrangian map folds.
                    // Measure its Jacobian in world units, not screen pixels.
                    float2 du = ddx(uv), dv = ddy(uv);
                    float strain = (length(du*dy.y-dv*dx.y)+length(dv*dx.x-du*dy.x))/det;
                    float area = abs(du.x*dv.y-du.y*dv.x)/det;
                    float stretch = max(smoothstep(2.4,5,strain),1-smoothstep(.15,.6,area));
                    float2 xy = uv + seed*9.41 + bend*(.44+stretch);
                    float3 swell = field(3.2*xy);
                    float2 warped = rotatePlane(xy)+swell.zy*float2(.026,-.026);
                    float3 curl = field(7.7*warped);
                    float2 fine = warped+.009*curl.yz;
                    float3 micro = field(19*fine);
                    float3 mist = field(47*rotatePlane(fine)+.27*micro.yz);
                    float footprint = max(length(du),length(dv));
                    float keep = (1-smoothstep(.004,.023,footprint))*(1-.82*stretch);
                    float fast = smoothstep(.32,2.1,speed);
                    float2 cell = (28+6*seed.x)*fine+.53*micro.yz+.29*mist.yz;
                    float width = clamp(footprint*10+.04*fast,.012,.18);
                    float rim = 1-smoothstep(.045,.126+width,fracture(cell));
                    float pore = 1-smoothstep(.036,.105+width,fracture(rotatePlane(cell)*2.17));
                    web += w*keep*(rim-.35);
                    pores += w*keep*(pore-.31);
                    float fineAir = field(83*fine+.52*mist.yz).x;
                    grain += w*((micro.x-.5)*(.95-.62*stretch)+keep*(mist.x+.64*fineAir-.82));
                    noise += w*(swell+.55*curl+.24*keep*micro);
                }
                strength = input.tangent.w*shore*(1-smoothstep(.009,.055,pixel));
                n = normalize(n+float3(noise.yz*(.079*shore+.081*strength),0));
                float air = pow(saturate(input.tangent.x),.65);
                float body = air+(noise.x-.87)*.42+.32*grain;
                float cover = smoothstep(.25,.63,body+.13*web);
                froth = shore*cover*saturate(input.tangent.x*19)*
                        saturate(.64+.22*web+.20*pores+.32*grain+.28*smoothstep(.5,.91,body));
            }
        }
        if (gpuWindEnabled() && enabled(8)) {
            float windStrength = 0.0;
            float3 windRippleN = ripple(input.world, pixel, shore, windStrength);
            n = normalize(n + float3(windRippleN.xy * 0.85, 0.0));
            strength = max(strength, windStrength);
        }
    } else {
        n = ripple(input.world,pixel,shore,strength);
        if (terrainEnabled(16384)) {
            float2 d = float2(wind[290].z,0);
            float2 xy = input.world.xy;
            float2 hi = float2(lakeOffset(xy+d,input.uv.y),lakeOffset(xy+d.yx,input.uv.y));
            float2 lo = float2(lakeOffset(xy-d,input.uv.y),lakeOffset(xy-d.yx,input.uv.y));
            float2 gradient = (hi-lo)/(2*d.x);
            // Negative Laplacian focuses transmitted sunlight under a crest.
            // Reuse the normal stencil and sample the centre at full resolution.
            convergence = (4*lakeOffset(xy,input.uv.y)-dot(hi+lo,float2(1)))/(d.x*d.x);
            disturbed = any(abs(gradient)>.00001);
            n = normalize(n-float3(gradient*shore,0));
        }
    }
    if (nearHeight(uint2(input.position.xy))<0)
        return underside(input,n,geometric,-v);
    Background bed = throughSurface(input,n);
    float fade = shore*smoothstep(0,fieldEnabled(1024) ? .018 : .092,bed.column);
    float shadow = sunVisibility(input.world,zenith);
    float F = enabled(32) ? fresnel(float3(waterF0),dot(n,v)).x*fade : 0;
    float3 env = reflectedLake(input,n,v,coverage);
    if (fieldEnabled(1048576)) {
        // Unresolved surface facets widen the reflected lobe in the rapids.
        F = lerp(F,.16*fade,.38*saturate(strength+bend));
    }
    float3 incidentSun = sunlight[9].rgb * cloudSun(input.world);
    float3 beam = incidentSun * shadow;
    float3 diffuse = skyIrradiance(zenith);
    // Scene-linear Beer-Lambert extinction in inverse metres. The solar
    // component also crosses the downwelling leg before reaching the bed.
    float3 sigma = waterExtinction(sediment);
    const float extinction = .69314718*sediment;
    float3 T = exp(-sigma * bed.path*fade);
    float down = 1.333 / sqrt(1.333*1.333-1+camera.towardLight.z*camera.towardLight.z);
    float3 sunT = exp(-sigma * down*bed.column*fade);
    float gain = causticGain(bed,strength,pixel);
    if (terrainEnabled(16384) && terrainEnabled(128)) {
        // Limit the first-order ray-density change at a fold. The focus
        // grows with depth, then loses contrast through extinction.
        // The narrow sun lobe concentrates into a fraction of a cell.
        // Bound its contrast on subpixel and distant wave fronts.
        float focus = convergence*bed.column*(1-1/1.333)*down*down;
        float contrast = 1-smoothstep(.35,1,pixel/wind[290].z);
        gain += clamp(6*focus,-.86,2.4)*fade*contrast*shadow*exp(-.65*bed.column);
    }
    gain *= exp(-extinction*bed.column);
    float3 volume = lerp(float3(.017,.062,.088),float3(.099,.112,.095),sediment)*(diffuse + beam*camera.towardLight.z*.74)/pi;
    float3 direct = bed.direct * sunT*T*(1-F)*(1+gain);
    float3 indirect = bed.indirect * T*(1-F);
    // Sky and planar reflection are already directionally occluded. Keep
    // screen-space ground AO off that lobe, especially at the shaded bank.
    direct += volume*(1-T)*(1-F) + F*env;
    float rough = fieldEnabled(1024) ? sqrt(.082*.082+.084*bend) : .082+.094*strength;
    if(fieldEnabled(65536)) rough = max(rough,.16);
    Material mat = {float3(0),rough,0,n,1};
    float3 glint = directBrdf(mat,v,camera.towardLight,waterF0)*beam*fade;
    if (fieldEnabled(1048576)) glint /= 1+.81*glint;
    direct += glint;
    if (!fieldEnabled(1024) && terrainEnabled(256) && bed.column < .065) {
        float line = smoothstep(.001,.012,bed.column)*(1-smoothstep(.012,.065,bed.column));
        float lace = field(input.world.xy*18 - wind[0].xy*(wind[0].z*.6)).x;
        direct += line*(.012+.033*lace)*(diffuse + beam*camera.towardLight.z)/pi;
    }
    if(fieldEnabled(65536)) {
        float3 bubbles = float3(.72,.83,.85)*(diffuse+beam*camera.towardLight.z)/pi;
        float boil = saturate(input.tangent.y)*saturate(froth);
        float2 rim = float2(ddx(froth),ddy(froth));
        float3 bubbleN = normalize(n-1.6*(camera.right*rim.x-camera.up*rim.y));
        bubbles *= .72+.48*saturate(dot(bubbleN,camera.towardLight));
        bubbles += .06*boil*incidentSun/pi;
        bubbles *= .65+.43*saturate(dot(n,camera.towardLight));
        direct = lerp(direct,bubbles,froth);
        indirect *= 1-froth;
    }
    Output o;
    o.albedoRoughness = float4(srgb(input.material.rgb),rough);
    if (fieldEnabled(65536|262144))
        o.albedoRoughness = float4(froth,input.tangent.y,sediment,exp(-extinction*bed.column));
    if (fieldEnabled(131072) && input.crest.x>0) {
        float cover = crestLayer(input.world,1.5*input.crest.x*shore,direct,indirect,n,geometric,o.albedoRoughness);
        // Crest tint is not advected foam. Preserve only the unoccluded
        // part of the measured froth in the material readback.
        if (fieldEnabled(65536|262144)) o.albedoRoughness.r = froth*(1-cover);
    }
    brushRing(input.world,direct,indirect);
    o.direct = float4(direct,1);
    o.indirect = float4(indirect,0);
    o.normals = float4(n*.5+.5,1);
    o.geometry = float4(geometric*.5+.5,shadow);
    // Sample-zero proof: ID, Fresnel, lower tap relative to pixel, rejected
    // footprint, sampled footprint, lit caustic and planar environment.
    // Bit 7 is private to fixed surface IDs. Preserve the planar coverage bit.
    bool reactive = fieldEnabled(1024) || disturbed
                    || (enabled(2048) && (strength>0 || !terrainEnabled(4096)));
    o.id = 2u | (uint(reactive)<<7) | (uint(round(F*255))<<8) | (uint(bed.offset.x+15)<<16)
         | (uint(bed.offset.y+15)<<21) | (uint(bed.blocked)<<26)
         | (uint(bed.refracted)<<27) | (uint(gain>.025 && any(bed.direct>.01))<<28)
         | (uint(coverage>.5 && F>0)<<31);
    return o;
}
