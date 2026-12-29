// Ground observer, spherical atmosphere. Hillaire-style sky-view LUT with
// Bruneton density profiles. Single scattering, lengths in km, extinction in km^-1.
static const float planet = 6360;
static const float observer = .2;
static const float3 betaR = float3(.005802, .013558, .033100);
static const float3 ozone = float3(.000650, .001881, .000085);
static const float3 incident = float3(11, 10.6, 10.2);
static const uint2 skySize = uint2(384, 128);

[[vk::binding(8,0)]] SamplerState linearSampler;
[[vk::binding(9,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> skyLut;
[[vk::binding(10,0)]] Texture2D<float4> skyView;
[[vk::binding(11,0)]] RWStructuredBuffer<float4> projection;
[[vk::binding(12,0)]] StructuredBuffer<float4> sunlight;

float pathToSpace(float h, float mu) {
    float z = (planet + h) * mu;
    return sqrt(z*z + (100 - h) * (2 * planet + 100 + h)) - z;
}

float altitude(float h, float mu, float t) {
    float r = planet + h;
    return sqrt(r*r + t * (2*r*mu + t)) - planet;
}

float3 density(float h) {
    return float3(exp(-h / 8), exp(-h / 1.2), saturate(1 - abs(h - 25) / 15));
}

float3 extinction(float3 rho) {
    return rho.x * betaR + rho.y * .00888 + rho.z * ozone;
}

float3 solarBeam(float h, float mu) {
    float distance = pathToSpace(h, mu);
    float3 opticalDepth = 0;
    [loop] for (int i = 0; i < 16; ++i) {
        float ds = distance * (2*i + 1) / 256;
        float t = distance * (i*i) / 256 + .5 * ds;
        float height = altitude(h, mu, t);
        if (height < 0) return 0;
        opticalDepth += extinction(density(height)) * ds;
    }
    return incident * exp(-opticalDepth);
}

[shader("compute")]
[numthreads(8,8,1)]
void skyMain(uint2 at : SV_DispatchThreadID) {
    float2 uv = (float2(at) + .5) / skySize;
    float mu = uv.y * uv.y;
    float a = (uv.x - .5) * 2 * pi;
    float3 ray = float3(sqrt(1-mu*mu) * float2(cos(a),sin(a)), mu);
    float nu = dot(ray, camera.towardLight);
    float rayleigh = 3 * (1 + nu*nu) / (16*pi);
    const float g = .8;
    float mie = rayleigh * 2 * (1-g*g) / ((2+g*g) * pow(1+g*g-2*g*nu, 1.5));
    float path = pathToSpace(observer, mu);
    float3 throughput = 1, radiance = 0;
    [loop] for (int i = 0; i < 32; ++i) {
        float ds = path * (2*i + 1) / 1024;
        float t = path * (i*i) / 1024 + .5*ds;
        float h = altitude(observer, mu, t);
        float solarMu = ((planet + observer) * camera.towardLight.z + t * nu) / (planet+h);
        float3 rho = density(h);
        float3 scatter = rayleigh * betaR * rho.x + mie * .007992 * rho.y;
        float3 sigma = extinction(rho);
        float3 transmittance = exp(-sigma * ds);
        float3 integral = select(sigma * ds < .001, float3(ds), (1 - transmittance) / max(sigma, 1e-10));
        radiance += throughput * solarBeam(h, solarMu) * scatter * integral;
        throughput *= transmittance;
    }
    skyLut[at] = float4(radiance, 1);
}

float3 upperSky(float3 ray) {
    float u = atan2(ray.y, ray.x) / (2*pi) + .5;
    float v = clamp(sqrt(saturate(ray.z)), .5 / skySize.y, 1 - .5 / skySize.y);
    return skyView.SampleLevel(linearSampler, float2(u,v), 0).rgb;
}

float sh(uint i, float3 d) {
    float values[9] = {.28209479, .48860251*d.y, .48860251*d.z, .48860251*d.x,
        1.09254843*d.x*d.y, 1.09254843*d.y*d.z, .31539157*(3*d.z*d.z-1),
        1.09254843*d.x*d.z, .54627422*(d.x*d.x-d.y*d.y)};
    return values[i];
}

groupshared float4 partial[64][9];

[shader("compute")]
[numthreads(64,1,1)]
void projectMain(uint lane : SV_GroupIndex) {
    // Equal solid-angle quadrature on the upper hemisphere. Keep the sun
    // and the lower hemisphere separate from the nine sky coefficients.
    [unroll] for (uint j = 0; j < 9; ++j) partial[lane][j] = 0;
    [loop] for (uint k = 0; k < 32; ++k) {
        float phi = 2*pi * (lane + .5) / 64;
        float z = (k + .5) / 32;
        float3 d = float3(float2(cos(phi),sin(phi)) * sqrt(1-z*z),z);
        float3 L = upperSky(d);
        [unroll] for (uint j = 0; j < 9; ++j) partial[lane][j].rgb += sh(j, d) * L;
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane < 9) {
        float3 value = 0;
        [loop] for (uint p = 0; p < 64; ++p) value += partial[p][lane].rgb;
        float cosineKernel = lane == 0 ? pi : (lane < 4 ? 2*pi/3 : pi/4);
        projection[lane] = float4(value * (2*pi/2048) * cosineKernel, 0);
    }
    if (lane == 0) {
        float3 beam = solarBeam(observer, camera.towardLight.z);
        float3 horizontal = 0;
        // Y10 = sqrt(3/4pi) z. Its integral yields horizontal irradiance.
        [loop] for (uint p = 0; p < 64; ++p) horizontal += partial[p][2].rgb;
        horizontal *= (2*pi/2048) / .48860251;
        // Mean linear reflectance of the ground, measured from the coarsest mip.
        float3 reflectance = enabled(1) ? float3(.0865,.0529,.0296) : float3(.045,.065,.060);
        projection[9] = float4(beam,1);
        projection[10] = float4(reflectance * (beam * camera.towardLight.z + horizontal) / pi,1);
    }
}

float3 skyIrradiance(float3 n) {
    if (!enabled(4)) return 0;
    float3 e = 0;
    [unroll] for (uint i = 0; i < 9; ++i) e += sh(i, n) * sunlight[i].rgb;
    // Exact clamped-cosine integral of a uniform lower hemisphere.
    return max(0, e) + sunlight[10].rgb * (.5*pi*(1-n.z));
}

float3 horizon(float3 d) {
    return lerp(upperSky(d), sunlight[10].rgb, smoothstep(0, .06, -d.z));
}

float3 atmosphere(float3 ray) {
    if (!enabled(4)) return 0;
    float r = .0046513; // half of the 0.533 degree solar diameter
    float edge = 1.0 / (imageSize().y * camera.scaleY);
    float angle = length(ray - camera.towardLight);
    float disk = 1 - smoothstep(r - edge, r + edge, angle);
    return horizon(ray) + disk * min(sunlight[9].rgb / (pi*r*r), 65000);
}

// Asymptotic single-scatter radiance in the water column. Keep this term
// independent of the reflected radiance and of the traversed distance.
float3 waterScatter() {
    float3 light = skyIrradiance(float3(0,0,1))+sunlight[9].rgb*saturate(camera.towardLight.z)*.74;
    return lerp(float3(.017,.062,.088),float3(.099,.112,.095),immersion[1].w)*light/pi;
}

float3 waterPath(float3 radiance, float metres) {
    float3 T = exp(-waterExtinction(immersion[1].w)*metres);
    return radiance*T+waterScatter()*(1-T);
}
