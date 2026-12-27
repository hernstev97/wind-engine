// Analytic AgX Base, output to an sRGB display. Scene radiance is linear Rec.709.
// The slope is 2.4 over 16.5 stops, anchored at 18% gray. Each scale solves
// the endpoint constraint of the power-1.5 sigmoid, at -10 and +6.5 EV.
float3 agx(float3 scene) {
    // Rec.709 -> Rec.2020 -> rotated, inset primaries.
    float3 inset = mul(float3x3(.54481475, .37378740, .08139786,
                                .14041695, .75413755, .10544550,
                                .08881042, .17887176, .73231782), max(scene, 0));
    float3 ev = clamp(log2(max(inset, 1e-10) / .18), -10.0, 6.5);
    float3 delta = ev * (2.4 / 16.5);
    float3 scale = select(delta < 0, float3(.56567561), float3(.71519829));
    float3 curve = .48943709 + delta / pow(1 + pow(abs(delta) / scale, 1.5), 2.0 / 3.0);
    float3 formed = pow(saturate(curve), 2.4);

    // Monotone channel curves preserve hue sector. Interpolate the middle
    // channel at fixed extrema for 40% of the post-formation hue rotation.
    float lo = min(inset.r, min(inset.g, inset.b));
    float span = max(inset.r, max(inset.g, inset.b)) - lo;
    float black = min(formed.r, min(formed.g, formed.b));
    float chroma = max(formed.r, max(formed.g, formed.b)) - black;
    formed = lerp(black + (inset - lo) * (chroma / max(span, 1e-10)), formed, .4);
    // Outset and return from the wider formation gamut. Apply the OETF once.
    return srgb(mul(float3x3(1.96488741, -.85598849, -.10889892,
                             -.29931336, 1.32639796, -.02708460,
                             -.16435274, -.23818396, 1.40253670), formed));
}
