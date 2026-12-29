[[vk::binding(4,0)]] Texture2D<float4> rockColor;
[[vk::binding(5,0)]] Texture2D<float4> rockNormal;
[[vk::binding(6,0)]] Texture2D<float4> groundColor;
[[vk::binding(7,0)]] Texture2D<float4> groundNormal;

[[vk::binding(45,0)]] Texture2D<float4> riverColor[32];
[[vk::binding(46,0)]] Texture2D<float4> riverNormal[32];

struct Material {
    float3 base;
    float rough;
    float metal;
    float3 normal;
    float ao;
};

float3 mappedNormal(float3 n, float3 t, float sign, float3 texel) {
    float3 b = sign * cross(n, t);
    float3 tangent = texel * 2 - 1;
    return normalize(t * tangent.x + b * tangent.y + n * tangent.z);
}

Material cliffMaterial(float2 uv, float3 n, float4 tangent, uint layer) {
    float2 dx = ddx(uv), dy = ddy(uv);
    float level = max(0,12.65+.5*log2(max(1e-12,max(dot(dx,dx),dot(dy,dy)))));
    float4 color = riverColor[NonUniformResourceIndex(layer)].SampleLevel(linearSampler,uv,level);
    float4 map = riverNormal[NonUniformResourceIndex(layer)].SampleLevel(linearSampler,uv,level);
    float3 t = normalize(tangent.xyz-n*dot(n,tangent.xyz));
    Material mat = {color.rgb,color.a,0,enabled(8)?mappedNormal(n,t,tangent.w,map.xyz):n,map.a};
    return mat;
}

Material scanMaterial(float2 uv, float3 n, float4 tangent) {
    float4 albedo = rockColor.Sample(linearSampler, uv);
    float4 map = rockNormal.Sample(linearSampler, uv);
    float3 detail = mappedNormal(n, normalize(tangent.xyz - n * dot(tangent.xyz,n)), tangent.w, map.xyz);
    // Keep the scan's high-frequency cavity detail. Its low frequencies
    // describe the same geometry the horizon integrator sees.
    float broad = rockNormal.SampleLevel(linearSampler, uv, 6).a;
    float cavity = saturate(map.a / max(broad, .01));
    Material mat = {albedo.rgb, albedo.a, 0, enabled(8) ? detail : n, cavity};
    return mat;
}

// Rotate tangent-space detail onto each projection. Flat maps preserve the
// interpolated mesh normal, including across vertical and inverted surfaces.
Material groundMaterial(float3 p, float3 n, int layer = -1) {
    float3 w = pow(abs(n), 4);
    w /= max(1e-6, w.x + w.y + w.z);
    float3 s = select(n < 0, float3(-1), float3(1));
    float3 tangents[3] = {float3(0,s.x,0), float3(0,0,s.y), float3(s.z,0,0)};
    float3 bitangents[3] = {float3(0,0,1), float3(1,0,0), float3(0,1,0)};
    float4 base = 0;
    float ao = 0;
    float3 gradient = 0;
    [unroll] for (int i = 0; i < 3; ++i) {
        float2 uv = float2(dot(p, tangents[i]), -dot(p, bitangents[i])) / (layer == 6 ? 1.24 : layer == 7 ? 3.64 : 2.17);
        float2 dx = ddx(uv), dy = ddy(uv);
        if (w[i] > .0001) {
            float4 texel;
            if (layer >= 0) {
                float level = max(0,12+.5*log2(max(1e-12,max(dot(dx,dx),dot(dy,dy)))));
                base += w[i] * riverColor[NonUniformResourceIndex(uint(layer))].SampleLevel(linearSampler, uv, level);
                texel = riverNormal[NonUniformResourceIndex(uint(layer))].SampleLevel(linearSampler, uv, level);
            } else {
                base += w[i] * groundColor.SampleGrad(linearSampler, uv, dx, dy);
                texel = groundNormal.SampleGrad(linearSampler, uv, dx, dy);
            }
            float3 map = texel.xyz * 2 - 1;
            gradient += w[i] * (map.x*tangents[i] + map.y*bitangents[i]) / max(.05, map.z);
            ao += w[i] * texel.a;
        }
    }
    float3 detail = normalize(n + gradient - n*dot(n,gradient));
    Material mat = {base.rgb, base.a, 0, enabled(8) ? detail : n, ao};
    return mat;
}

float3 fresnel(float3 f0, float cosine) {
    float x = 1-saturate(cosine);
    return f0 + (1-f0) * (x*x*x*x*x);
}

// Directional and cosine-weighted average energy missing after a single
// Smith-GGX scatter. Least-squares fit to the white furnace integral in
// scripts/fit_ggx.py (max absolute residuals 0.0103 and 0.001 on its grid).
float loss(float a, float cosine) {
    float x = max(.001, cosine);
    float q = a / (a + x);
    float4 polynomial = float4(-.14935, 3.31042, -5.15527, 2.15577)
        + a*(float4(-5.42931,19.83771,-29.31112,15.76906)
        + a*(float4(12.57173,-33.29280,40.96713,-19.07861)
        + a* float4(-2.76322,2.28732,-.88928,1.18620)));
    return saturate(q*(1-q)*dot(polynomial,float4(1,q,q*q,q*q*q)) + .39146*a*x*log(1+1/x));
}

float averageLoss(float a) {
    return a*(.09010+a*(2.25853+a*(-3.55321+a*(2.50958-a*.71461))));
}

// Reciprocal multi-scatter term for conductors. Average the Schlick Fresnel
// over a cosine distribution, then sum the geometric series of interreflections.
float3 metalReturn(float alpha, float nv, float3 f0) {
    float3 f = f0 + (1-f0)/21;
    float missing = averageLoss(alpha);
    return loss(alpha,nv) * f*f*(1-missing) / (1-f*missing);
}

// Trowbridge-Reitz NDF, height-correlated Smith visibility (including 1/4NoLNoV).
float3 directBrdf(Material mat, float3 v, float3 light, float dielectricF0 = .04) {
    float3 n = mat.normal;
    float3 h = normalize(v + light);
    float nl = saturate(dot(n, light)), nv = max(.001, dot(n,v));
    if (nl <= 0) return 0;
    float nh = saturate(dot(n,h));
    float alpha = max(.0025, mat.rough*mat.rough);
    float a2 = alpha*alpha;
    float d = (1 - nh*nh) + nh*nh*a2;
    float D = a2 / (pi*d*d);
    float V = .5 / (nl*sqrt(a2+(1-a2)*nv*nv) + nv*sqrt(a2+(1-a2)*nl*nl));
    float3 F = fresnel(lerp(float3(dielectricF0), mat.base, mat.metal), dot(v,h));
    float3 specular = D*V*F;
    if (mat.metal > 0) {
        specular += metalReturn(alpha,nv,mat.base) * loss(alpha,nl) / (pi*averageLoss(alpha));
    }
    return ((1-F) * (1-mat.metal) * mat.base / pi + (enabled(32) ? specular : 0)) * nl;
}

float3 reflectedSky(float3 p, float3 d, float alpha, float3 irradiance) {
    // Smooth only the angular footprint spanned by one GGX quadrature cell.
    float width = .004 + .45 * alpha;
    if (!enabled(1) || p.z <= .001) return horizon(d);
    float3 sky = upperSky(d);
    if (d.z > width) return sky;
    float3 ground = sunlight[10].rgb;
    if (d.z < -.001) {
        float distance = -p.z/d.z;
        float3 hit = p + d * distance;
        float mip = clamp(log2(1 + 1890 * distance * (.05 + alpha)), 0, 12);
        ground = groundColor.SampleLevel(linearSampler, hit.xy * float2(1,-1) / 2.17, mip).rgb * irradiance / pi;
    }
    return lerp(ground,sky,smoothstep(-width,width,d.z));
}

float3 specularEnvironment(Material mat, float3 p, float3 v, float3 f0, float nv,
                           out float3 reflectedFraction) {
    float3 n = mat.normal;
    float alpha = max(.0025, mat.rough * mat.rough);
    reflectedFraction = lerp(fresnel(f0,nv), f0, mat.rough);
    if (!enabled(4)) return 0;
    // Broad dielectric lobes use the cosine-convolved environment.
    if (mat.metal == 0 && mat.rough >= .5) {
        reflectedFraction = (f0 + (1-f0)/21) * (1-.55*alpha);
        return enabled(32) ? skyIrradiance(n) / pi * reflectedFraction : 0;
    }
    float3 tangent = normalize(cross(abs(n.z) < .99 ? float3(0,0,1) : float3(1,0,0), n));
    float3 bitangent = cross(n,tangent);
    float3 irradiance = sunlight[9].rgb * camera.towardLight.z + skyIrradiance(float3(0,0,1));
    // Stretch the view into the hemisphere of visible GGX microfacets.
    // The projected spherical cap has a uniform solid-angle parameterization.
    float3 localView = float3(dot(v,tangent),dot(v,bitangent),nv);
    float3 stretched = normalize(localView * float3(alpha,alpha,1));
    float lambdaV = sqrt(1 + alpha*alpha*(1/(nv*nv)-1));
    float3 sum = 0, energy = 0;
    // A Fibonacci endpoint closes the golden-angle pattern without
    // clustering its last samples. Rough dielectric films see a smooth sky
    // lobe. Keep full quadrature for sharp lobes, metals and the scan floor.
    int count = !enabled(1) && mat.metal == 0 && mat.rough >= .2 ? 34 : 64;
    [loop] for (int i = 0; i < count; ++i) {
        float z = 1 - (1+stretched.z)*(i+.5)/count;
        float phi = i * 2.39996323;
        float3 cap = float3(sqrt(saturate(1-z*z))*float2(cos(phi),sin(phi)),z);
        float3 m = normalize((cap+stretched)*float3(alpha,alpha,1));
        float3 h = m.x*tangent + m.y*bitangent + m.z*n;
        float vh = saturate(dot(v,h));
        float3 d = 2*vh*h - v;
        float nl = dot(n,d);
        if (nl <= 0) continue;
        // Height-correlated Smith G2/G1 after cancelling the VNDF density.
        float lambdaL = sqrt(1 + alpha*alpha*(1/(nl*nl)-1));
        float3 weight = fresnel(f0,vh) * (1 + lambdaV) / (lambdaL + lambdaV);
        if (enabled(32)) sum += reflectedSky(p,d,alpha,irradiance) * weight;
        energy += weight;
    }
    float3 multiple = mat.metal * metalReturn(alpha,nv,f0) * skyIrradiance(n) / pi;
    reflectedFraction = saturate(energy / count);
    return enabled(32) ? sum / count + multiple : 0;
}

float3 indirectBrdf(Material mat, float3 p, float3 v) {
    float3 f0 = lerp(float3(.04),mat.base,mat.metal);
    float nv = max(.001,dot(mat.normal,v));
    float3 F;
    float3 specular = specularEnvironment(mat,p,v,f0,nv,F);
    float3 diffuse = (1 - F) * (1 - mat.metal) * mat.base * skyIrradiance(mat.normal) / pi;
    return diffuse + specular;
}
