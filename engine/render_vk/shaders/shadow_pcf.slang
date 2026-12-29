[[vk::binding(2,0)]] Texture2D<float> shadowMap;
[[vk::binding(3,0)]] SamplerComparisonState shadowSampler;

float3 lightRight() { return normalize(cross(-camera.towardLight, float3(0,0,1))); }

// Enclose the entire 64 m cube for arbitrary sun elevations. Use the same
// conversion in the caster projection and the receiver-plane correction.
float depthScale() { return terrainEnabled(1) ? 1.0 / 112 : 1.0 / 32; }
bool cascaded() { return (camera.shadows & 2u) != 0; }

// By default the far tile keeps the original whole-world footprint. Nearer orthographic
// projections follow the main eye, including for mirrored receivers.
float3 shadowEye() {
    float3 eye = camera.eye;
    if ((camera.shadows & 8u) != 0) eye.z = 2*camera.mirrorLevel-eye.z;
    return eye;
}

float splitRadius(uint tile) {
    if (!cascaded() || tile == 2) return camera.shadowRadius;
    return tile == 0 ? min(4.5,camera.shadowRadius*.48) : min(15,camera.shadowRadius*.80);
}

// Two continuous fades share three tiles. Beyond the near split, bring in
// a tighter middle projection on tile 0. Once it carries the entire weight,
// tile 1 is free for the tighter far projection. Tile 2 always covers GI.
float focusWeight() { return float((camera.shadows >> 10) & 63u)/31; }

float radiusOf(uint tile) {
    if (tile == 0 && focusWeight() > 0) return 3.5;
    if (tile == 1 && focusWeight() > 1) return 5.0;
    return splitRadius(tile);
}

float2 projectLight(float3 p) {
    float3 right = lightRight();
    return float2(dot(p,right),-dot(p,cross(right,-camera.towardLight)));
}

float3 projectTile(float3 p, uint tile) {
    float radius = radiusOf(tile);
    float2 snap = float2(int(camera.shadows << 8) >> 24, int(camera.shadows) >> 24);
    if (focusWeight() > float(tile))
        snap = round(projectLight(float3(camera.eye.xy,0))*(1024/radius));
    else if (cascaded() && tile < 2)
        snap = round(projectLight(shadowEye())*(1024/radius));
    return float3(projectLight(p)/radius - snap/1024, .5-dot(p,camera.towardLight)*depthScale());
}

float3 lightPoint(float3 p) { return projectTile(p,(camera.shadows >> 8) & 3u); }

float2 atlas(float2 uv, uint tile) {
    return float2((uv.x+tile)/3,uv.y);
}

// A 20% radial overlap lies entirely within the smaller map at every FOV.
uint splitAt(float distance, out float blend) {
    uint tile = distance < .9*splitRadius(0) ? 0 : (distance < .9*splitRadius(1) ? 1 : 2);
    blend = tile < 2 ? smoothstep(.70,.90,distance/splitRadius(tile)) : 0;
    return tile;
}

float sampleTile(float3 p, uint tile) {
    float3 q = projectTile(p,tile);
    if (any(abs(q.xy) >= .999)) return 1;
    return shadowMap.SampleCmpLevelZero(shadowSampler,atlas(q.xy*.5+.5,tile),q.z);
}

// Small foliage and diffuse probes already integrate over a finite footprint.
float coarseVisibility(float3 p) {
    if (camera.shadows == 0) return 1;
    if (!cascaded()) return sampleTile(p,0);
    if (focusWeight() >= 1) return sampleTile(p,2);
    float blend;
    uint tile = splitAt(length(p-shadowEye()),blend);
    float v = sampleTile(p,tile);
    if (blend > 0) v = lerp(v,sampleTile(p,tile+1),blend);
    if (focusWeight() > 0) v = lerp(v,sampleTile(p,2),focusWeight());
    return v;
}

// Toroidal void-and-cluster ranks, quantized to 16 strata (four bits per
// cell). Index in world light space, independent of atlas scrolling. The
// Halton phase only perturbs the disk during jittered temporal integration.
float rotation(float3 p) {
    static const uint rows[8] = {0x94b37b0c,0xf68d1f63,0x0c25948a,0x47be6d2e,
                                0xb1930c58,0x2d4fa81f,0x5a762c3a,0x1e0d95e7};
    int2 cell = int2(floor(projectLight(p)*256)) & 7;
    uint rank = (rows[cell.y] >> (4*cell.x)) & 15;
    return (rank/16.0 + .25*jitterPixels().x)*2*pi;
}

float2 disk(int i, int count, float2 axis) {
    float a = i * 2.39996323;
    float2 v = float2(cos(a),sin(a))*sqrt((i+.5)/count);
    return v.x*axis + v.y*float2(-axis.y,axis.x);
}

float filteredTile(float3 p, float3 n, float2 slope, float sine, float cosine,
                   float2 axis, uint tile) {
    float texel = radiusOf(tile)/1024;
    float3 q = projectTile(p + n*(texel*(.35+.85*sine)),tile);
    if (any(abs(q.xy) > .985) || q.z <= 0 || q.z >= 1) return 1;
    float2 uv = q.xy*.5+.5;
    float bias = texel*(.24+.62*min(3.0,sine/max(cosine,.1)));
    float z = q.z-bias*depthScale();
    // Search raw D32 depths. Compare against the tangent plane at the
    // actual texel centre, otherwise a sloping receiver blocks itself.
    float total = 0, blockers = 0;
    float search = clamp(.045/texel,2,12);
    if ((camera.shadows & 16u) != 0) {
        [unroll] for (int i=0; i<13; ++i) {
            float2 offset = i == 0 ? float2(0) : (i<=4 ? disk(i-1,4,axis)*1.5 : disk(i-5,8,axis)*search);
            int2 tap = int2(uv*2048+offset);
            float depth = shadowMap.Load(int3(tap+int2(tile*2048,0),0));
            float plane = z+dot(float2(tap)+.5-uv*2048,slope)*texel*depthScale();
            if (depth < plane) {
                total += max(0,q.z-depth);
                blockers += 1;
            }
        }
    }
    // A distant light subtends a fixed angle. Convert mean caster distance
    // back to metres before determining the projected disk in this tile.
    float separation = total/(max(1,blockers)*depthScale());
    float width = (camera.shadows & 16u) != 0 ? clamp(.018*separation/texel,.62,13) : 2.1;
    float sum = 0;
    [unroll] for (int j=0; j<24; ++j) {
        float2 offset = disk(j,24,axis)*width;
        float compare = z+dot(offset,slope)*texel*depthScale();
        sum += shadowMap.SampleCmpLevelZero(shadowSampler,atlas(uv+offset/2048,tile),compare);
    }
    return sum/24;
}
float legacyVisibility(float3 p, float3 geometric) {
    if (camera.shadows == 0) return 1;
    float3 l = camera.towardLight;
    // A receiver cannot see the sun below its own geometric horizon.
    // PCF depth bias alone can leak light through a zero-thickness sheet.
    if (dot(geometric, l) <= 0) return 0;
    float texel = 2 * camera.shadowRadius / 2048;
    float cosine = saturate(dot(geometric, l));
    float sine = sqrt(saturate(1 - cosine * cosine));
    float3 q = lightPoint(p + geometric * (texel * (.35 + .85 * sine)));
    if (any(abs(q.xy) > .994) || q.z <= 0 || q.z >= 1) return 1;
    float2 uv = q.xy * .5 + .5;
    float3 right = lightRight();
    // Offset each comparison along the receiver plane. Keep grazing slopes bounded.
    float2 slope = float2(dot(geometric, right), -dot(geometric, cross(right, -l))) / max(cosine, .2);
    float bias = texel * (.24 + .62 * min(3.0, sine / max(cosine, .1)));
    float sum = 0;
    [unroll] for (int i = 0; i < 16; ++i) {
        float a = i * 2.39996323;
        float2 offset = float2(cos(a), sin(a)) * sqrt((i + .5) / 16) * 2.1;
        float compare = q.z + (dot(offset, slope) * texel - bias) * depthScale();
        sum += shadowMap.SampleCmpLevelZero(shadowSampler, atlas(uv + offset / 2048.0,0), compare);
    }
    return sum / 16.0;
}

float sunVisibility(float3 p, float3 n) {
    if (!cascaded()) return legacyVisibility(p,n);
    float cosine = saturate(dot(n,camera.towardLight));
    if (cosine <= 0) return 0;
    float sine = sqrt(saturate(1-cosine*cosine));
    float2 slope = projectLight(n)/max(cosine,.2);
    float blend;
    float distance = length(p-shadowEye());
    uint tile = splitAt(distance,blend);
    float focus = focusWeight();
    if (focus >= 1) {
        tile = 0;
        blend = (focus-1)*smoothstep(.70,.90,distance/splitRadius(1));
    }
    float angle = rotation(p);
    float2 axis = float2(cos(angle),sin(angle));
    float v = filteredTile(p,n,slope,sine,cosine,axis,tile);
    if (blend > 0)
        v = lerp(v,filteredTile(p,n,slope,sine,cosine,axis,tile+1),blend);
    if (focus > 0 && focus < 1)
        v = lerp(v,filteredTile(p,n,slope,sine,cosine,axis,0),focus);
    return v;
}
