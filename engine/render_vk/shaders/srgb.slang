float3 srgb(float3 rgb) {
    float3 x = saturate(rgb);
    return select(x <= .0031308, 12.92 * x, 1.055 * pow(x, 1.0 / 2.4) - .055);
}
