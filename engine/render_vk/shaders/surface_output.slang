struct Output {
    float4 direct : SV_Target0;
    uint id : SV_Target1;
    float4 albedoRoughness : SV_Target2;
    float4 normals : SV_Target3;
    float4 geometry : SV_Target4;
    float4 indirect : SV_Target5;
};

void brushRing(float3 world, inout float3 direct, inout float3 indirect) {
    // Measure the command's XY falloff on the visible triangles themselves.
    // fwidth keeps the contour legible on a steep face or distant shoreline.
    if (camera.brushTool != 0) {
        float distance = length(world.xy - camera.brushCenter);
        float scale = clamp(fwidth(distance), .00001, .15);
        float edge = min(abs(distance - camera.brushRadius), max(0, distance - 1.5*scale)) / scale;
        float3 color = camera.brushTool == 1 ? float3(.04, 4, 2.2)
                     : camera.brushTool == 2 ? float3(5, 1.15, .06) : float3(.08, 2.1, 5);
        float weight = 1 - smoothstep(1.35, 2.35, edge);
        direct = lerp(direct, color * (1-smoothstep(.55, 1.2, edge)), weight);
        indirect *= 1-weight;
    }
}
