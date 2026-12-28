// Full-resolution linear opaque lighting, resolved before drawing the lake.
// MIN depth covers every sample that can contribute to the resolved color.
[[vk::binding(24,0)]] Texture2D<float4> mirror;
[[vk::binding(33,0)]] Texture2D<float4> bedDirect;
[[vk::binding(34,0)]] Texture2D<float4> bedIndirect;
[[vk::binding(35,0)]] Texture2D<float> bedDepth;

bool fieldEnabled(uint flag) { return localField && terrainEnabled(flag); }

static const float waterF0 = .02037; // Air to fresh water, IOR 1.333.
static const float3 zenith = float3(0,0,1);

float2 localWind(float2 world) {
    float2 cell = clamp(world * .25 + 8, 0, 16);
    uint2 at = min(uint2(cell), 15u);
    float2 w = cell - float2(at);
    uint i = 1u + at.x + 17u*at.y;
    return lerp(lerp(wind[i].xy, wind[i+1].xy, w.x),
                lerp(wind[i+17].xy, wind[i+18].xy, w.x), w.y);
}

// Keep the phase axes attached to the prevailing flow. Local gusts change
// the slope and crosswind spread without spinning the whole wave pattern.
float3 ripple(float2 world, float pixel, float shore, out float strength) {
    float2 breeze = localWind(world);
    strength = saturate(length(breeze)*.37);
    if (strength == 0 || !enabled(8)) return zenith;
    float2 axis = normalize(wind[0].xy);
    float2 side = float2(-axis.y,axis.x);
    float2 p = float2(dot(world,axis),dot(world,side));
    float t = wind[0].z;
    float across = dot(breeze,side);
    float2 swell = float2(sin(dot(p,float2(4.1,1.3))-6.5*t),
                          sin(dot(p,float2(6.6,-3.9))-8.7*t));
    float2 q = p + .039*swell;
    float4 crest = sin(float4(dot(q,float2(13.7,4.2)),dot(q,float2(21.2,-7.3)),
                              dot(q,float2(27.5,17.4)),dot(q,float2(43.6,-4.8))) -
                       t*float4(11.9,14.8,17.9,20.8));
    float2 slope = .016*swell + float2(dot(crest,float4(.029,.033,.02,.025)),
                                         dot(crest,float4(.009,-.012,.013,-.003)))
                          * (1-smoothstep(.03,.095,pixel));
    float2 r = q + .013*crest.xw;
    float2 capillary = field(r*float2(14,6) - float2(4.7*t,.21*t)).yz;
    slope += float2(.046,.025) * capillary * (1-smoothstep(.009,.051,pixel));
    slope.y += across * slope.x * .31;
    slope *= strength * shore * (1-smoothstep(.11,.38,pixel));
    return normalize(float3(-axis*slope.x - side*slope.y,1));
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
    if (!terrainEnabled(8) || !enabled(32) || abs(input.uv.y-camera.mirrorLevel)>.0005) return sky;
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
void crestLayer(float3 world, float blend, inout float3 direct, inout float3 indirect,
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
                 * sunVisibility(world,zenith);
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
}

[shader("fragment")]
Output waterMain(Varying input, out uint mask : SV_Coverage) {
    mask = 0xffffffffu;
    if (localField && input.id==10) {
        float r2 = dot(input.uv,input.uv);
        float coverage = saturate(1-r2);
        float age = -input.metal;
        float opacity = lerp(.30,.028,input.emission)*coverage*coverage*
                        smoothstep(0,.04,age)*(1-smoothstep(.15,.42,age));
        if(opacity<.001) { mask=0; return (Output)0; }
        float3 light = skyIrradiance(zenith)+sunlight[9].rgb*saturate(camera.towardLight.z);
        Output o = (Output)0;
        o.direct = float4(float3(.64,.77,.8)*light/pi,opacity);
        o.id = 10;
        return o;
    }
    if (localField && input.id==9) {
        float t = input.uv.y;
        float2 f = float2(input.uv.x,t-wind[1].z);
        float3 broad = field(f*float2(6,4));
        float2 drift = float2(input.world.x+input.world.y,input.world.z);
        float3 billow = field(drift*float2(6,4)+broad.x*.5);
        float2 warped = f + float2(.029,.032)*broad.yz + .013*billow.yz;
        float3 streak = field(warped*float2(26,9));
        float3 fine = field(warped*float2(88,16)+streak.x*.63);
        float3 lace = field(warped*float2(212,19)+fine.x*.6);
        float3 spray = field(drift*float2(49,31)+streak.x*.41);
        float mix = dot(float4(broad.x,streak.x,fine.x,lace.x),float4(.23,.24,.15,.11))
                    +.14*billow.x+.13*spray.x;
        float air = smoothstep(.005,.48,t+.37*(mix-.5));
        float impact = smoothstep(input.tangent.z-.19,input.tangent.z,t+.1*(fine.x-.5));
        float3 lateral = float3(input.tangent.xy,0);
        float3 n = normalize(input.normal + lateral*(.22*broad.y+.15*streak.y+.08*fine.y));
        float3 v = normalize(camera.eye-input.world);
        float3 light = skyIrradiance(n)+sunlight[9].rgb*(.5+.45*saturate(dot(n,camera.towardLight)));
        float3 sky = horizon(reflect(-v,n));
        float fresnelWeight = .05+.83*pow(1-saturate(dot(v,n)),5);
        float3 glass = lerp(float3(.038,.076,.086)*light/pi,sky,fresnelWeight);
        float white = smoothstep(.14,.81,mix);
        float3 bubbles = float3(.75,.89,.92)*light*(.22+.89*white)/pi;
        float density = saturate(air*(.26+white)+impact*.53);
        float3 shade = lerp(glass,bubbles,density);
        float3 geometric = n;
        float3 indirect = 0;
        float4 material = float4(lerp(float3(.055,.13,.14),float3(.75,.89,.92),density),.13+.47*density);
        if(t<.18) crestLayer(input.world,(.18-t)/.14,shade,indirect,n,geometric,material);
        Output o = (Output)0;
        o.direct = float4(shade,1);
        o.normals = float4(.5+.5*n,1);
        o.geometry = float4(.5+.5*geometric,1);
        o.albedoRoughness = material;
        o.id = 9;
        return o;
    }
    if (input.id == 8) {
        float r2 = dot(input.uv,input.uv);
        if (r2>1) { mask = 0; return (Output)0; }
        float3 normal = normalize(camera.right*input.uv.x + camera.up*input.uv.y
                                  - camera.forward*sqrt(saturate(1-r2)));
        float glint = pow(saturate(dot(normal,normalize(camera.towardLight-camera.forward))),12);
        Output drop = (Output)0;
        drop.direct = float4(float3(.33,.56,.67)*(.55+1.6*r2) + sunlight[9].rgb*(.08+glint),1);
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
            if (gap <= .0005 || geometric.z < .15 || input.crest.z > .35) {
                mask = 0;
                return (Output)0;
            }
        }
        if (input.wetnessOrDepth <= 0) {
            mask = 0;
            return (Output)0;
        }
        if (terrainEnabled(65536|262144)) {
            bend = input.crest.y;
            sediment = wind[1].y*(terrainEnabled(524288) ? 1 : input.tangent.z);
            if(terrainEnabled(65536)) {
                float2 offset[3] = {input.material.xy,input.material.zw,input.uv};
                float3 noise = 0;
                [unroll] for(int k=0;k<3;++k) {
                    float w = (1-cos(2*pi*(wind[1].x-k/3.)))/3;
                    float2 xy = input.world.xy+offset[k];
                    // Taper sub-frame wavelengths against the 60 Hz transport rate.
                    float2 fine = rotatePlane(xy);
                    noise += w*(field(6*xy)+.6*field(13*fine)+.21*field(28*xy));
                }
                strength = input.tangent.w*shore*(1-smoothstep(.009,.055,pixel));
                n = normalize(n+float3(noise.yz*.103*strength,0));
                float air = pow(saturate(input.tangent.x),.65);
                float lace = field(input.world.xy*44+noise.x*.62).x;
                float cover = smoothstep(.16,1.02,air+(noise.x-.88)*1.06*input.tangent.w);
                froth = shore*cover*saturate(input.tangent.x*17)*(.51+.49*lace);
            }
        }
    } else {
        n = ripple(input.world.xy,pixel,shore,strength);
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
    Background bed = throughSurface(input,n);
    float fade = shore*smoothstep(0,fieldEnabled(1024) ? .018 : .092,bed.column);
    float shadow = sunVisibility(input.world,zenith);
    float F = enabled(32) ? fresnel(float3(waterF0),dot(n,v)).x*fade : 0;
    float3 env = reflectedLake(input,n,v,coverage);
    float3 beam = sunlight[9].rgb * shadow;
    float3 diffuse = skyIrradiance(zenith);
    // Scene-linear Beer-Lambert extinction in inverse metres. The solar
    // component also crosses the downwelling leg before reaching the bed.
    float3 sigma = terrainEnabled(64) ? float3(.93,.442,.316) : 0;
    const float extinction = .69314718*sediment;
    sigma += extinction;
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
    float3 volume = lerp(float3(.022,.076,.073),float3(.18,.15,.087),sediment)*(diffuse + beam*camera.towardLight.z*.74)/pi;
    float3 direct = bed.direct * sunT*T*(1-F)*(1+gain);
    float3 indirect = bed.indirect * T*(1-F);
    // Sky and planar reflection are already directionally occluded. Keep
    // screen-space ground AO off that lobe, especially at the shaded bank.
    direct += volume*(1-T)*(1-F) + F*env;
    float rough = fieldEnabled(1024) ? sqrt(.082*.082+.084*bend) : .082+.094*strength;
    if(fieldEnabled(65536)) rough = max(rough,.15);
    Material mat = {float3(0),rough,0,n,1};
    direct += directBrdf(mat,v,camera.towardLight,waterF0)*beam*fade;
    if (!fieldEnabled(1024) && terrainEnabled(256) && bed.column < .065) {
        float line = smoothstep(.001,.012,bed.column)*(1-smoothstep(.012,.065,bed.column));
        float lace = field(input.world.xy*18 - wind[0].xy*(wind[0].z*.6)).x;
        direct += line*(.012+.033*lace)*(diffuse + beam*camera.towardLight.z)/pi;
    }
    if (v.z < 0 && enabled(4)) {
        // The opaque snapshot precedes sky composition. A clear sample
        // viewed from below must transmit sky inside Snell's window.
        float3 exitRay = refract(-v,-n,1.333);
        float3 pathT = exp(-sigma*distance(input.world,camera.eye));
        float3 air = bedDepth[int2(input.position.xy)] < 1 ? bed.direct + bed.indirect
                                                        : atmosphere(exitRay);
        float trans = exitRay.z > 0 ? 1-fresnel(float3(waterF0),dot(n,-v)).x : 0;
        direct = lerp(volume,lerp(sunlight[10].rgb,air,trans),pathT);
        indirect = 0;
    }
    if(fieldEnabled(65536)) {
        float3 bubbles = float3(.72,.83,.85)*(diffuse+beam*camera.towardLight.z)/pi;
        direct = lerp(direct,bubbles,froth);
        indirect *= 1-froth;
    }
    Output o;
    o.albedoRoughness = float4(srgb(input.material.rgb),rough);
    if (fieldEnabled(65536|262144))
        o.albedoRoughness = float4(froth,input.tangent.y,sediment,exp(-extinction*bed.column));
    if (fieldEnabled(131072) && input.crest.x>0)
        crestLayer(input.world,1.5*input.crest.x*shore,direct,indirect,n,geometric,o.albedoRoughness);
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
