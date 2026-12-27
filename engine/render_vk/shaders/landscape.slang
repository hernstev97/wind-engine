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

float3 strata(float2 uv, float pixelWidth, float rock, out float2 gradient) {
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
    return float3(broad.x, detail, joint);
}

float3 landscape(float3 p, inout float3 n, float3 soil, float wet, inout float rough,
                 out float rock) {
    float3 dx = ddx(p), dy = ddy(p);
    float pixelWidth = max(length(dx), length(dy));
    float3 weights = n * n;
    weights *= weights;
    weights /= dot(weights, float3(1));
    float slope = 1 - abs(n.z);
    rock = smoothstep(0.105, 0.235, slope);
    float2 g;
    float3 texel = strata(p.xy, pixelWidth, rock, g);
    float3 gradient = float3(g, 0);
    if (terrainEnabled(2) && (weights.x > 0 || weights.y > 0)) {
        float2 a, b;
        float3 yz = strata(p.yz, pixelWidth, rock, a);
        float3 zx = strata(p.zx, pixelWidth, rock, b);
        texel = weights.x * yz + weights.y * zx + weights.z * texel;
        gradient = weights.x * float3(0, a.x, a.y) + weights.y * float3(b.y, 0, b.x)
                 + weights.z * gradient;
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
    float3 damp = lerp(mud * (0.35 + 1.17 * detail), base * 0.23, 0.25 + 0.6 * rock);
    base = lerp(base, damp, smoothstep(0.0,0.78,wet));
    rough = lerp(rough - 0.17 * rock + 0.11 * (detail - 0.5), 0.18 + 0.21 * detail, wet);
    n = normalize(n - (gradient - n * dot(gradient, n)) * (1 - 0.53 * wet));
    return base;
}

// Fixed level, optically deeper away from the bank. Small capillary waves
// perturb lighting only, never the physical waterline or the depth plane.
float3 lake(float3 p, float column, inout float3 n, float3 deep) {
    float2 q = rotatePlane(p.xy);
    float a = field(q * float2(1.9, 8.2)).x;
    float b = field(rotatePlane(q) * float2(4.1, 15.6) + 0.81 * a).x;
    float footprint = max(length(ddx(q)), length(ddy(q)));
    float2 waves = (float2(a,b) - .5) * float2(.073,.12);
    waves *= 1 - smoothstep(float2(.05,.024), float2(.18,.1), footprint);
    n = normalize(float3(waves, 1));
    float3 tint = lerp(float3(0.051, 0.133, 0.094), deep, 1 - exp(-1.65 * column));
    return tint * lerp(0.37, 1.0, smoothstep(0, 0.21, column));
}

[[vk::binding(24,0)]] Texture2D<float4> mirror;
// Normal-incidence air/water reflectance for IOR 1.333.
static const float waterF0 = .02037;

float3 lakeEnvironment(Varying input, Material mat, float3 v, out float reflected) {
    reflected = 0;
    float3 n = mat.normal;
    float F = fresnel(float3(waterF0), dot(n,v)).x;
    float3 volume = (1-F) * mat.base * skyIrradiance(n) / pi;
    if (!enabled(32)) return volume;
    // Sample the atmospheric LUT without a second solar disk. The direct
    // specular lobe already integrates the attenuated beam and PCF shadow.
    float3 environment = enabled(4) ? horizon(reflect(-v, n)) : 0;
    if (terrainEnabled(8)) {
        float2 uv = input.position.xy / float2(imageSize());
        float2 tilt = float2(dot(n.xy, camera.right.xy), dot(n.xy, camera.forward.xy));
        uv += tilt * float2(.18, .35) * saturate(input.wetnessOrDepth * 6);
        float2 edge = 1.0 / float2(imageSize());
        float4 hit = mirror.SampleLevel(linearSampler, clamp(uv, edge, 1-edge), 0);
        reflected = hit.a;
        environment = environment * (1-hit.a) + hit.rgb;
    }
    return volume + F * environment;
}
