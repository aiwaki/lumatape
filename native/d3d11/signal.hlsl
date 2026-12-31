// LumaTape · shared Direct3D and Vulkan signal math.
#ifdef LT_D3D9
// SM3 compiles each preset separately. Only the frame parameters vary.
sampler2D frameTex : register(s0);
float4 LTFrame : register(c0);
float4 LTScreen : register(c1);
float4 LTArea : register(c2);
float4 LTSourceUV : register(c3);
#define LTSize LTFrame.xy
#define LTTimeMs LTFrame.z
#define radius LTScreen.x
#define glass LTScreen.y
#define LTCurvature LTScreen.w
#else
#ifdef LT_VULKAN
[[vk::binding(0, 0)]] Texture2D<float4> frameTex;
[[vk::binding(1, 0)]] SamplerState linearClamp;
[[vk::push_constant]] cbuffer Frame {
#else
Texture2D<float4> frameTex : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Frame : register(b0) {
#endif
    float2 LTSize;
    float LTTimeMs;
    int LTPreset;
    float radius;
    float glass;
    float LTWhite;
    float LTCurvature;
    float4 LTArea;
    float4 LTSourceUV;
};
#endif
#define LTDX float2(1.0 / LTSize.x, 0)
#define LTDY float2(0, 1.0 / LTSize.y)
#define LT_SDR (BUFFER_COLOR_SPACE == 1)

#ifdef LT_D3D9
float4 LTVertex(float2 xy : POSITION0) : POSITION0
{
    return float4(xy, 0.0, 1.0);
}
#else
void LTVertex(uint id : SV_VertexID, out float4 clip : SV_Position, out float2 uv : TEXCOORD0)
{
    uv = float2(id == 1 ? 2.0 : 0.0, id == 2 ? 2.0 : 0.0);
    clip = float4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, 0.0, 1.0);
}
#endif

float3 LTDecode(float3 c)
{
    float3 a = abs(c);
    return sign(c) * lerp(a / 12.92, pow((a + 0.055) / 1.055, 2.4), step(0.04045, a));
}

float3 LTEncode(float3 c)
{
    float3 a = abs(c);
    return sign(c) * lerp(a * 12.92, 1.055 * pow(a, 1.0 / 2.4) - 0.055, step(0.0031308, a));
}

#if BUFFER_COLOR_SPACE == 3
// SMPTE ST 2084. Do chroma and phosphor math in the same Rec.709 basis
// as scRGB. Signed components after changing primaries are intentional.
static const float LTM1 = 2610.0 / 16384.0;
static const float LTM2 = 2523.0 / 32.0;
static const float LTC1 = 3424.0 / 4096.0;
static const float LTC2 = 2413.0 / 128.0;
static const float LTC3 = 2392.0 / 128.0;

float3 LTFromPQ(float3 code)
{
    float3 u = pow(saturate(code), 1.0 / LTM2);
    float3 c = pow(max(u - LTC1, 0.0) / (LTC2 - LTC3 * u), 1.0 / LTM1) * (10000.0 / LTWhite);
    return float3(dot(c, float3( 1.660491, -0.587641, -0.072850)),
                  dot(c, float3(-0.124550,  1.132900, -0.008350)),
                  dot(c, float3(-0.018151, -0.100579,  1.118730)));
}

float3 LTToPQ(float3 c)
{
    float3 rgb = float3(dot(c, float3(0.627404, 0.329283, 0.043313)),
                        dot(c, float3(0.069097, 0.919540, 0.011363)),
                        dot(c, float3(0.016391, 0.088013, 0.895596)));
    float3 u = pow(saturate(rgb * (LTWhite / 10000.0)), LTM1);
    return pow((LTC1 + LTC2 * u) / (1.0 + LTC3 * u), LTM2);
}
#endif

float3 LTLinear(float3 c)
{
#ifdef LT_VK_SRGB
    // The sRGB image view already decodes each texel before filtering.
    return c;
#elif LT_SDR
    return LTDecode(c);
#elif BUFFER_COLOR_SPACE == 2
    return c * (80.0 / LTWhite);
#else
    return LTFromPQ(c);
#endif
}

float3 LTRead(float2 uv)
{
#ifdef LT_D3D9
    return tex2Dlod(frameTex, float4(uv, 0.0, 0.0)).rgb;
#else
    return frameTex.SampleLevel(linearClamp, uv, 0).rgb;
#endif
}

float3 LTSignal(float2 uv)
{
#if LT_SDR && !defined(LT_VK_SRGB)
    return LTRead(uv);
#else
    return LTEncode(LTLinear(LTRead(uv)));
#endif
}

float3 LTToYC(float3 c)
{
    return float3(dot(c, float3(0.299, 0.587, 0.114)),
                  dot(c, float3(-0.168736, -0.331264, 0.5)),
                  dot(c, float3(0.5, -0.418688, -0.081312)));
}

float3 LTFromYC(float3 c)
{
    return c.x + float3(1.402 * c.z, -0.344136 * c.y - 0.714136 * c.z, 1.772 * c.y);
}

float3 LTBleed(float2 uv, float strength)
{
    float3 yc = LTToYC(LTSignal(uv));
    float2 bleed = (LTToYC(LTSignal(uv - LTDX * 1.5)).yz + LTToYC(LTSignal(uv - LTDX * 3.0)).yz) * 0.5;
    yc.yz = lerp(yc.yz, bleed, strength * 0.65);
    if (strength > 0.25)
    {
        float2 dx = LTDX * (LTSize.y / 480.0);
        float2 trail = LTToYC(LTSignal(uv - dx * 2.0)).yz * 0.32
                     + LTToYC(LTSignal(uv - dx * 5.0)).yz * 0.28
                     + LTToYC(LTSignal(uv - dx * 9.0)).yz * 0.24
                     + LTToYC(LTSignal(uv - dx * 14.0)).yz * 0.16;
        trail.y = lerp(trail.y, LTToYC(LTSignal(uv + dx * 2.0)).z, 0.24);
        yc.yz = lerp(yc.yz, trail, smoothstep(0.25, 0.95, strength) * 0.94);
    }
#if LT_SDR
    return LTDecode(saturate(LTFromYC(yc)));
#else
    return LTDecode(LTFromYC(yc));
#endif
}

// Only Soft TV needs the wide kernel. Its bleed (0.12) has no long tape
// trail. Keep the strength constant so the compiler can discard those taps.
float3 LTSoft(float2 uv, float3 center)
{
    float sigma = clamp(LTSize.y / 480.0, 0.9, 3.5);
    float4 lo = exp(-float4(1, 4, 9, 16) / (2.0 * sigma * sigma));
    float4 hi = exp(-float4(25, 36, 49, 64) / (2.0 * sigma * sigma));
    float4 weight = float4(lo.x + lo.y, lo.z + lo.w, hi.x + hi.y, hi.z + hi.w);
    float4 offset = float4(1, 3, 5, 7) + float4(lo.y, lo.w, hi.y, hi.w) / weight;
    float3 wide = center;
    wide += (LTBleed(uv - LTDX * offset.x, 0.12) + LTBleed(uv + LTDX * offset.x, 0.12)) * weight.x;
    wide += (LTBleed(uv - LTDX * offset.y, 0.12) + LTBleed(uv + LTDX * offset.y, 0.12)) * weight.y;
    wide += (LTBleed(uv - LTDX * offset.z, 0.12) + LTBleed(uv + LTDX * offset.z, 0.12)) * weight.z;
    wide += (LTBleed(uv - LTDX * offset.w, 0.12) + LTBleed(uv + LTDX * offset.w, 0.12)) * weight.w;
    return wide / (1.0 + 2.0 * dot(weight, float4(1, 1, 1, 1)));
}

float LTNoise(float2 p, float tick)
{
#ifdef LT_D3D9
    // SM3 has no 32-bit bitwise operators.
    float3 h = frac(float3(p, tick) * float3(0.1031, 0.1030, 0.0973));
    h += dot(h, h.yzx + 33.33);
    return frac((h.x + h.y) * h.z) - 0.5;
#else
    uint3 x = uint3(p, tick);
    uint h = x.x * 1664525u + x.y * 1013904223u + x.z * 747796405u;
    h ^= h >> 16u;
    h *= 2246822519u;
    h ^= h >> 13u;
    return float(h & 65535u) / 65535.0 - 0.5;
#endif
}

float3 LTGrain(float3 c, float2 pixel, float2 q, float amount)
{
    float tick = 1.0 + floor(LTTimeMs * 0.024);
    c += LTNoise(floor(pixel), tick) * amount * 0.10;
    if (amount > 0.12)
    {
        float tape = smoothstep(0.12, 0.75, amount);
        // floor((pixel / size) * grid) can select the previous noise cell
        // on exact boundaries. Pixel centers times the even grid are integral.
#ifdef LT_D3D9
        // Avoid integer division and keep exact grid boundaries in their cell.
        float2 cell = floor(((pixel - LTArea.xy) * float2(320, 480) + 0.5) / LTArea.zw);
#else
        float2 cell = float2(uint2((pixel - LTArea.xy) * float2(320, 480)) / uint2(LTArea.zw));
#endif
        if (LTCurvature > 0.0) cell = floor(q * float2(320, 480));

        float2 pair = floor(cell * float2(0.5, 1.0));
        float luma = LTNoise(cell, tick + 101.0);
        float row = LTNoise(float2(0, cell.y), tick + 401.0);
        float3 yc = LTToYC(c);
        yc.x += tape * (luma * 0.065 + row * 0.012);
        yc.yz += tape * float2(LTNoise(pair, tick + 211.0), LTNoise(pair, tick + 307.0)) * 0.055;
        c = LTFromYC(yc);
    }
    return c;
}

#ifdef LT_D3D9
float4 LTPixel(float2 pos : VPOS) : COLOR0
{
    // The D3D9 rasterizer places the first pixel center at (0, 0).
    float2 pixel = floor(pos) + 0.5;
    float2 uv;
#else
float4 LTPixel(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float2 pixel = pos.xy;
#endif
    // Same order as crt.frag: destination area, glass, radial warp, crop.
    // Measure coverage in physical pixels so corners stay circular on ultrawide.
    float2 local = pixel - LTArea.xy;
    float2 q = local / LTArea.zw;
    if (any(q < 0.0) || any(q >= 1.0)) return float4(0, 0, 0, 1);
    float2 edge = abs(local - LTArea.zw * 0.5) - LTArea.zw * 0.5 + radius;
    float dist = length(max(edge, 0.0)) + min(max(edge.x, edge.y), 0.0) - radius;
    float coverage = radius > 0 ? 1.0 - smoothstep(-0.75, 0.75, dist) : 1.0;
    float2 centered = q * 2.0 - 1.0;
    if (LTCurvature > 0.0) {
        q = (centered * (1.0 + LTCurvature * 0.09 * dot(centered, centered)) + 1.0) * 0.5;
        if (any(q < 0.0) || any(q > 1.0)) return float4(0, 0, 0, 1);
    }
    uv = LTSourceUV.xy + q * LTSourceUV.zw;
#ifdef LT_D3D9
    float4 source = tex2Dlod(frameTex, float4(uv, 0.0, 0.0));
#else
    float4 source = frameTex.SampleLevel(linearClamp, uv, 0);
#endif

    // CRT = scanlines, mask, bloom, softness. Signal = vignette, bleed, noise.
    float4 crt;
    float3 signal;
    if (LTPreset == 0)      { crt = float4(.12, .04,  .06, .08); signal = float3(.10, 0,   0);   }
    else if (LTPreset == 1) { crt = float4(.62, .42,  .18, .10); signal = float3(.24, 0,   0);   }
    else if (LTPreset == 2) { crt = float4(.16, .025, .44, .76); signal = float3(.18, .12, .01); }
    else if (LTPreset == 3) { crt = float4(.14, .02,  .10, .20); signal = float3(.14, .50, .24); }
    else                    { crt = float4(.10, .015, .08, .28); signal = float3(.16, .92, .62); }

    float3 center = LTLinear(source.rgb);
    float3 image = center;
    if (signal.y > 0.0)
        image = LTBleed(uv, signal.y);
    float3 a = LTLinear(LTRead(uv - LTDX));
    float3 b = LTLinear(LTRead(uv + LTDX));
    float3 c = LTLinear(LTRead(uv - LTDY));
    float3 d = LTLinear(LTRead(uv + LTDY));
    float3 color = lerp(image, (image * 4.0 + a + b + c + d) / 8.0, crt.w);
    if (LTPreset == 2)
    {
        float softness = smoothstep(0.30, 0.90, crt.w);
        color = lerp(color, LTSoft(uv, image), softness);
        float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
        color = lerp(color, luma.xxx, softness * 0.18);
        color = sign(color) * pow(abs(color), 1.0 - softness * 0.08);
    }

    float3 e = LTLinear(LTRead(uv - LTDX * 2.0));
    float3 f = LTLinear(LTRead(uv + LTDX * 2.0));
    float3 glow = max(a - 0.65, 0.0) + max(b - 0.65, 0.0) + max(c - 0.65, 0.0)
                + max(d - 0.65, 0.0) + max(e - 0.65, 0.0) + max(f - 0.65, 0.0);
    color += glow * (crt.z / 12.0);
    if (crt.z > 0.20)
    {
        float3 halo = max(center - 0.50, 0.0) * 0.40;
        halo += (max(a - 0.50, 0.0) + max(b - 0.50, 0.0)) * 0.22;
        halo += (max(e - 0.50, 0.0) + max(f - 0.50, 0.0)) * 0.08;
        color += halo * (crt.z - 0.20) * 0.20;
    }

    float classic = smoothstep(0.35, 0.60, crt.x);
    float rows = min(LTSize.y * LTSourceUV.w, LTArea.w / 3.0);
    rows = lerp(rows, min(rows, 240.0), classic);
    color *= 1.0 + crt.x * lerp(0.22, 0.50, classic) * cos(q.y * rows * 6.283185307);
    float scale = lerp(1.0, max(1.0, LTArea.w / 720.0), classic);
    float stripe = fmod(floor(pixel.x / scale), 3.0);
    float3 mask = float3(stripe == 0.0, stripe == 1.0, stripe == 2.0) * 1.5 - 0.5;
    color *= 1.0 + mask * crt.y * 0.24;
    color *= 1.0 - signal.x * 0.22 * smoothstep(0.35, 1.65, dot(centered, centered));

    color *= 1.0 - glass * 0.20 * pow(max(abs(centered.x), abs(centered.y)), 8.0);
    color += float3(.018,.023,.026) * glass * pow(max(0.0, 1.0 - length((q - float2(.32,.08))*float2(.75,2.5))), 5.0);
#if LT_SDR
    float3 encoded = LTEncode(max(color, 0.0));
    if (signal.z > 0.0)
        encoded = LTGrain(encoded, pixel, q, signal.z);
    return float4(saturate(encoded) * coverage, source.a);
#else
    if (signal.z > 0.0)
        color = LTDecode(LTGrain(LTEncode(color), pixel, q, signal.z));
    #if BUFFER_COLOR_SPACE == 2
        return float4(color * (LTWhite / 80.0) * coverage, source.a);
    #else
        return float4(LTToPQ(color * coverage), source.a);
    #endif
#endif
}
