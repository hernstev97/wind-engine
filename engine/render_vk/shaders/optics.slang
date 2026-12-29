#include "srgb.slang"
#include "tonemap_agx.slang"
#include "display.slang"

struct Optics {
    uint2 size;
    uint flags, level;
    float seconds;
    uint reset;
};
[[vk::push_constant]] ConstantBuffer<Optics> settings;
[[vk::binding(19,0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> finalColor;
[[vk::binding(41,0)]] Texture2D<float4> linearScene;
[[vk::binding(64,0)]] Texture2D<float4> resolvedScene;

float3 sampleScene(float2 uv) {
    if ((settings.flags&8)!=0) return resolvedScene.SampleLevel(postSampler,uv,0).rgb;
    return linearScene.SampleLevel(postSampler,uv,0).rgb;
}
float3 sceneAt(int2 at) {
    if ((settings.flags&8)!=0) return resolvedScene[at].rgb;
    return linearScene[at].rgb;
}
[[vk::binding(59,0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> result;
[[vk::binding(61,0)]] RWStructuredBuffer<float> meter;

float luminance(float3 rgb) { return dot(rgb,float3(.2126,.7152,.0722)); }
float4 karis(float3 c) {
    // Limit single-sample influence without clipping hue. Use the same
    // shoulder as the bright end of the display transform for the solar disk.
    c *= min(1,16/max(.001,luminance(c)));
    return float4(c,1)/(1+luminance(c));
}
float3 tap(float2 uv, float2 base, float2 extent) {
    float2 xy = base+clamp(uv,.5,extent-.5);
    return pyramid.SampleLevel(postSampler,xy*inverseAtlas(settings.size),0).rgb;
}

[shader("compute")]
[numthreads(8,8,1)]
void bloomDown(uint2 at : SV_DispatchThreadID) {
    uint2 size = settings.size;
    uint level = settings.level;
    uint2 extent = mipSize(size,level);
    if (any(at>=extent)) return;
    float2 uv = (float2(at)+.5)/extent;
    float3 c;
    if (level==0) {
        // Four bilinear 2x2 groups cover the entire 4x4 source footprint.
        float2 d = 1.0/float2(size);
        float4 sum = karis(sampleScene(uv+d))
                   + karis(sampleScene(uv-d))
                   + karis(sampleScene(uv+float2(d.x,-d.y)))
                   + karis(sampleScene(uv+float2(-d.x,d.y)));
        c = sum.rgb/sum.a;
    } else {
        float2 src = mipSize(size,level-1), base = mipOrigin(size,level-1);
        float2 p = uv*src;
        c = .5*tap(p,base,src) + .125*(tap(p-1,base,src)+tap(p+1,base,src)
                +tap(p+float2(-1,1),base,src)+tap(p+float2(1,-1),base,src));
    }
    result[at+mipOrigin(size,level)] = float4(c,1);
}

[shader("compute")]
[numthreads(8,8,1)]
void bloomUp(uint2 at : SV_DispatchThreadID) {
    uint2 size = settings.size;
    uint level = settings.level;
    uint2 extent = mipSize(size,level);
    if (any(at>=extent)) return;
    float2 src = mipSize(size,level+1), base = mipOrigin(size,level+1);
    float2 p = (float2(at)+.5)*(src/float2(extent));
    float3 c = tap(p+float2(-1,0),base,src)+tap(p+float2(1,0),base,src)
              +tap(p+float2(0,-1),base,src)+tap(p+float2(0,1),base,src);
    c += 2*(tap(p+.5,base,src)+tap(p-.5,base,src)
            +tap(p+float2(-.5,.5),base,src)+tap(p+float2(.5,-.5),base,src));
    uint2 dst = at+mipOrigin(size,level);
    result[dst] = float4(lerp(result[dst].rgb,c/12,.68),1);
}

// Meter a fixed stratified grid with a smooth centre weight. One shared
// histogram needs no global atomic, clearing pass or host read per frame.
groupshared uint bins[64];
[shader("compute")]
[numthreads(256,1,1)]
void exposureMain(uint lane : SV_GroupIndex) {
    if (lane<64) bins[lane] = 0;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint j=0;j<16;++j) {
        uint i = lane+256*j;
        float2 uv = (float2(i%64,i/64)+.5)/64;
        float2 p = 2*uv-1;
        float y = luminance(sampleScene(uv));
        uint bin = uint(clamp((log2(max(y,.00024414))+12)*4,0,63));
        InterlockedAdd(bins[bin],1+uint(15*exp2(-3*dot(p,p))));
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane==0) {
        float total = 0;
        [unroll] for (uint k=0;k<64;++k) total += bins[k];
        float accumulated = 0, ev = 0;
        [unroll] for (uint k=0;k<64;++k) {
            float mass = max(0,min(accumulated+bins[k],.95*total)-max(accumulated,.05*total));
            ev += mass*((k+.5)*.25-12);
            accumulated += bins[k];
        }
        // Soft shoulders at +/-1.35 stops, rate limited in EV, never
        // overshooting the metered value on a long or interrupted frame.
        float target = 1.35*tanh((log2(.18)-ev/(.9*total))/1.35);
        // The first dispatch has no previous sample in device memory.
        float old = 0;
        [branch] if (settings.reset==0) old = log2(meter[0]);
        float t = settings.seconds;
        float delta = (target-old)*(1-exp2(-t*(target<old ? 3.2 : 1.8)));
        meter[0] = exp2(old+clamp(delta,-1.8*t,1.2*t));
        meter[1] = 4096;
    }
}

// Measure support in a perceptual space. A saturated yellow texel can
// have the same linear luminance as a much brighter-looking neutral glint.
// Squaring restores homogeneity so the limiting scale preserves hue.
float coreStrength(float3 rgb) {
    float light = dot(sqrt(max(0,rgb)),float3(.25,.5,.25));
    return light*light;
}

[shader("compute")]
[numthreads(16,8,1)]
void displayMain(uint2 at : SV_DispatchThreadID) {
    if (any(at>=settings.size)) return;
    float3 center = sceneAt(int2(at));
    // A subpixel glint still contributes to the wide lens lobes. Limit the
    // sharp core to its strongest spatial support before filmic compression.
    // No temporal carry, and no smoothing of an edge or a coherent highlight.
    float y = coreStrength(center);
    // Bound the *exposed* core. A dim pinprick in the shade can cross
    // the highlight threshold as the histogram opens up under an arch.
    float gain = (settings.flags&2)!=0 ? metering[0] : 1;
    float threshold = .27/max(1,gain);
    if (y>threshold && (settings.flags&1)!=0) {
        float support = 0;
        [unroll] for (int j=-1;j<=1;++j) {
            [unroll] for (int i=-1;i<=1;++i) {
                if (i!=0 || j!=0) {
                    int2 q = clamp(int2(at)+int2(i,j),0,int2(settings.size)-1);
                    // A clamped tap on the image edge cannot support itself.
                    if (any(q!=int2(at))) support = max(support,coreStrength(sceneAt(q)));
                }
            }
        }
        center *= min(1,max(threshold,support)/y);
    }
    float3 hdr = develop(center,at,settings.size,(settings.flags&1)!=0,(settings.flags&2)!=0);
    finalColor[at] = float4((settings.flags&4)!=0 ? agx(hdr) : srgb(hdr),1);
}
