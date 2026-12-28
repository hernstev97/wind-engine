// Project a single meter-scaled material onto all three world planes. No UVs or
// chunk origins enter the pattern. Filter the fine grain at the pixel footprint.
float2 randomCell(int2 cell) {
    uint2 h = uint2(cell) * uint2(0x9e3779b9u, 0x85ebca6bu);
    h = (h ^ h.yx >> 16u) * uint2(0x7feb352du, 0x846ca68bu);
    h ^= h.yx >> 15u;
    return float2(h & 65535u) / 65535.0;
}

// Value and analytic spatial derivatives. Differencing shaded pixel quads
// instead would amplify noise into a screen-aligned 2x2 pattern on steep faces.
float3 field(float2 p) {
    int2 cell = int2(floor(p));
    float2 f = frac(p);
    float2 w = f * f * (3 - 2 * f);
    float a = randomCell(cell).x;
    float b = randomCell(cell + int2(1,0)).x;
    float c = randomCell(cell + int2(0,1)).x;
    float d = randomCell(cell + int2(1,1)).x;
    float low = lerp(a, b, w.x);
    float high = lerp(c, d, w.x);
    float2 slope = float2(lerp(b - a, d - c, w.y), high - low) * (6 * f * (1 - f));
    return float3(lerp(low, high, w.y), slope);
}

float2 rotatePlane(float2 p) {
    return float2(0.8 * p.x + 0.6 * p.y, -0.6 * p.x + 0.8 * p.y);
}

// Two nearest jittered sites give a scale-independent distance to a rock fracture.
float fracture(float2 p) {
    int2 cell = int2(floor(p));
    float2 uv = frac(p);
    float2 nearest = float2(8.0);
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 offset = int2(i, j);
            float2 d = float2(offset) + 0.15 + 0.7 * randomCell(cell + offset) - uv;
            float r = dot(d, d);
            nearest.y = min(nearest.y, max(r, nearest.x));
            nearest.x = min(nearest.x, r);
        }
    }
    return sqrt(nearest.y) - sqrt(nearest.x);
}

// Return derivatives in the original projection axes, undoing the domain rotation.
float2 unrotate(float2 p) {
    return float2(0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y);
}

// Offset overlapping grains at two scales. Smooth height derivatives
// keep sun-facing edges bright without outlining each grain.
float gravelBed(float2 p, float pixelWidth, inout float2 gradient) {
    float3 pebbles = field(p);
    float3 scatter = field(2.63*p + .37*pebbles.x);
    float fine = 1-smoothstep(.08,.27,pixelWidth);
    float h = pebbles.x + (scatter.x-.5)*.49*fine;
    float height = smoothstep(.49,.77,h);
    float slope = 4*height*(1-height);
    float filter = 1-smoothstep(.087,.45,pixelWidth);
    gradient += filter*(.51*slope+.12*height)*(pebbles.yz+.83*fine*scatter.yz);
    return filter*(.18*(height-.34) - .067*slope + .22*fine*(scatter.x-.5));
}

float3 strata(float2 uv, float pixelWidth, float rock, float bed, out float2 gradient) {
    float2 q = rotatePlane(uv);
    float3 broad = field(0.85 * q);
    float3 medium = field(3.43 * uv + 1.7 * broad.x);
    float3 grain = field(9.71 * q + 1.3 * medium.x);
    // Outside their filter footprints these octaves are exactly their mean.
    // Avoid three projections of hashes and derivatives that cannot contribute.
    float3 fines = float3(0.5, 0, 0), grit = fines;
    if (pixelWidth < 0.047)
        fines = lerp(field(33.7 * uv), fines, smoothstep(0.012, 0.047, pixelWidth));
    if (pixelWidth < 0.017)
        grit = lerp(field(97 * q), grit, smoothstep(0.003, 0.017, pixelWidth));
    float detail = 0.34 * medium.x + 0.28 * grain.x + 0.21 * fines.x + 0.17 * grit.x;
    float joint = 0;
    if (rock > 0) {
        float2 warp = float2(medium.x, broad.x) * 0.32 + float2(grain.x, fines.x) * 0.083;
        float crack = fracture(q * 1.22 + warp);
        joint = (1 - smoothstep(0.006, 0.057 + pixelWidth, crack)) * smoothstep(0.24, 0.76, medium.x);
    }
    gradient = lerp(0.44, 1.0, rock) *
        (0.13 * medium.yz + 0.17 * unrotate(grain.yz) + 0.15 * fines.yz + 0.19 * unrotate(grit.yz));
    if (bed > 0 && pixelWidth < .025) {
        float2 slope = 0;
        float gravel = gravelBed(q*18.6 + medium.x, pixelWidth*18.6, slope);
        float coverage = bed*(1-rock*.76)*smoothstep(.19,.62,medium.x);
        detail += coverage*gravel;
        gradient += coverage*unrotate(slope);
    }
    return float3(broad.x, detail, joint);
}

float3 landscape(float3 p, inout float3 n, float3 soil, float wet, float bed, inout float rough,
                 out float rock, bool stoneSurface = false) {
    float3 dx = ddx(p), dy = ddy(p);
    float pixelWidth = max(length(dx), length(dy));
    float3 weights = n * n;
    weights *= weights;
    weights /= dot(weights, float3(1));
    float slope = 1 - abs(n.z);
    rock = stoneSurface ? 1 : smoothstep(0.105, 0.235, slope);
    // Smoothly drop negligible axes on the local bed and steep banks.
    // Normalize the retained weights so the same material covers the seam.
    if (!terrainEnabled(2)) weights = float3(0,0,1);
    else if (terrainEnabled(1024)) {
        weights *= smoothstep(.003,.015,weights);
        weights /= dot(weights,float3(1));
    }
    float3 texel = 0, gradient = 0;
    // The projected material is written to UNORM8. Match the scan path's
    // sub-quantum cutoff on near-flat receivers, retaining all three axes
    // on sloping terrain. Renormalize to keep constant albedo invariant.
    if (!terrainEnabled(1024)) {
        weights = select(weights > .0001,weights,0);
        weights /= dot(weights,float3(1));
    }
    if (weights.z > 0) {
        float2 g;
        texel = weights.z * strata(p.xy, pixelWidth, rock, bed, g);
        gradient = weights.z * float3(g, 0);
    }
    if (weights.x > 0) {
        float2 a;
        texel += weights.x * strata(p.yz, pixelWidth, rock, bed, a);
        gradient += weights.x * float3(0, a.x, a.y);
    }
    if (weights.y > 0) {
        float2 b;
        texel += weights.y * strata(p.zx, pixelWidth, rock, bed, b);
        gradient += weights.y * float3(b.y, 0, b.x);
    }

    float broad = texel.x, detail = texel.y, crack = texel.z;
    float meadow = smoothstep(0.19, 0.88, 0.56 * broad + 0.44 * detail);
    float3 grass = soil * lerp(float3(0.38,0.61,0.52), float3(1.19,1.16,0.83), meadow);
    grass = lerp(grass, float3(0.245,0.161,0.079), smoothstep(0.64, 0.82, detail) * 0.7);
    float3 stone = lerp(float3(0.119,0.129,0.127), float3(0.418,0.342,0.249),
                        smoothstep(0.18, 0.9, broad * 0.43 + detail * 0.57));
    stone *= (1 - 0.74 * crack);
    float3 base = lerp(grass, stone, rock) * (0.38 + 1.24 * detail);
    // Keep the underlying fractures and fine sediment visible through the
    // dark wet layer. Saturation follows the connected, interpolated bank.
    float3 mud = lerp(float3(0.045,0.029,0.018), float3(0.098,0.067,0.039), broad);
    float3 damp = lerp(mud * (0.35 + 1.17 * detail), base * .415, 0.25 + 0.6 * rock);
    base = lerp(base, damp, wet * (.74 + .26*wet));
    rough = lerp(rough - 0.17 * rock + 0.11 * (detail - 0.5), 0.285 + 0.19 * detail, wet);
    // Sand and rounded gravel replace the thin specular film below the
    // connected waterline. The same triplanar relief continues under water.
    float3 sand = lerp(float3(.101,.078,.045), float3(.34,.283,.174),
                       smoothstep(.16,.78,.28*broad + .72*detail));
    float speckle = saturate((detail-.35)*3.1);
    float3 gravel = lerp(sand, stone, .24 + .62*rock) * (.44 + .91*speckle);
    base = lerp(base, gravel, bed);
    rough = lerp(rough, .76 + .16*detail, bed);
    n = normalize(n - (gradient - n * dot(gradient, n)) * (1 - 0.53 * wet + 1.18*bed));
    return base;
}
