float phaseHG(float mu, float g) {
    float q = 1+g*g-2*g*clamp(mu,-1,1);
    return (1-g*g)*rsqrt(q)/(4*pi*q);
}

// A stationary projection in metres. Incommensurate wave vectors avoid
// repeated noise tiles and keep clearings fixed when the camera moves.
float cloudSun(float3 world) {
    if (!terrainEnabled(1u<<22)) return 1;
    float2 p = world.xy-world.z*camera.towardLight.xy/max(.12,camera.towardLight.z);
    float2 q = p+float2(13*sin(dot(p,float2(.014,.019))),9*cos(dot(p,float2(-.022,.031))));
    float n = sin(dot(q,float2(.023,.011)))+.64*cos(dot(q,float2(.018,-.044)))
            +.47*sin(dot(q,float2(.081,.037)))+.23*cos(dot(q,float2(.052,.126)));
    return 1-.34*smoothstep(-1.25,1.28,n)*smoothstep(8,24,length(world-camera.eye));
}
