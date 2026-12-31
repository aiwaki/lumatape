#pragma once

// SDR counterpart of d3d11/signal.hlsl. The game back buffer is copied to
// a linear-filtered, clamp-to-edge RGBA8 texture without sRGB conversion.
namespace lt {
inline constexpr const char *glVertexShader = R"GLSL(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

inline constexpr const char *glFragmentShader = R"GLSL(#version 330 core
layout(location = 0) out vec4 frag;
uniform sampler2D frameTex;
uniform int LTRemote;
uniform vec4 LTFrame;    // width, height, time in milliseconds, preset (float)
uniform vec4 LTScreen;   // radius in pixels, glass, reference white, curvature
uniform vec4 LTArea;     // top-left origin, extent in physical pixels
uniform vec4 LTSourceUV; // top-left origin, normalized source extent

vec3 decodeSRGB(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}
vec3 encodeSRGB(vec3 c) {
    c = max(c, 0.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}
vec3 toYC(vec3 c) {
    return vec3(dot(c, vec3(0.299, 0.587, 0.114)),
                dot(c, vec3(-0.168736, -0.331264, 0.5)),
                dot(c, vec3(0.5, -0.418688, -0.081312)));
}
vec3 fromYC(vec3 yc) {
    return yc.x + vec3(1.402 * yc.z, -0.344136 * yc.y - 0.714136 * yc.z, 1.772 * yc.y);
}
vec3 readSignal(vec2 uv) { return textureLod(frameTex, uv, 0.0).rgb; }
vec3 bleed(vec2 uv, vec2 dx, float strength) {
    vec3 yc = toYC(readSignal(uv));
    vec2 smear = (toYC(readSignal(uv - dx * 1.5)).yz + toYC(readSignal(uv - dx * 3.0)).yz) * 0.5;
    yc.yz = mix(yc.yz, smear, strength * 0.65);
    if (strength > 0.25) {
        vec2 stepUV = dx * (LTFrame.y / 480.0);
        vec2 trail = toYC(readSignal(uv - stepUV *  2.0)).yz * 0.32
                   + toYC(readSignal(uv - stepUV *  5.0)).yz * 0.28
                   + toYC(readSignal(uv - stepUV *  9.0)).yz * 0.24
                   + toYC(readSignal(uv - stepUV * 14.0)).yz * 0.16;
        trail.y = mix(trail.y, toYC(readSignal(uv + stepUV * 2.0)).z, 0.24);
        yc.yz = mix(yc.yz, trail, smoothstep(0.25, 0.95, strength) * 0.94);
    }
    return decodeSRGB(clamp(fromYC(yc), 0.0, 1.0));
}
vec3 softTV(vec2 uv, vec2 dx, vec3 center) {
    float sigma = clamp(LTFrame.y / 480.0, 0.9, 3.5);
    vec4 lo = exp(-vec4(1, 4, 9, 16) / (2.0 * sigma * sigma));
    vec4 hi = exp(-vec4(25, 36, 49, 64) / (2.0 * sigma * sigma));
    vec4 weight = vec4(lo.x + lo.y, lo.z + lo.w, hi.x + hi.y, hi.z + hi.w);
    vec4 offset = vec4(1, 3, 5, 7) + vec4(lo.y, lo.w, hi.y, hi.w) / weight;
    vec3 wide = center;
    for (int i = 0; i < 4; ++i) {
        vec2 tap = dx * offset[i];
        wide += (bleed(uv - tap, dx, 0.12) + bleed(uv + tap, dx, 0.12)) * weight[i];
    }
    return wide / (1.0 + 2.0 * dot(weight, vec4(1.0)));
}
float grainNoise(uvec2 p, uint tick) {
    uint h = p.x * 1664525u + p.y * 1013904223u + tick * 747796405u;
    h ^= h >> 16u;
    h *= 2246822519u;
    h ^= h >> 13u;
    return float(h & 65535u) / 65535.0 - 0.5;
}
vec3 grain(vec3 c, vec2 pixel, vec2 q, float amount) {
    // RDP encodes the composited image, including our noise. Fresh random
    // RGB at every pixel defeats inter-frame compression. Keep a stationary
    // luma texture, leaving game motion, phosphor, bleed and geometry intact.
    if (LTRemote != 0) {
        float grit = grainNoise(uvec2(pixel), 1u);
        float line = grainNoise(uvec2(0u, uint(q.y * 480.0)), 402u);
        return c + amount * (grit * 0.045 + line * 0.026);
    }
    uint tick = 1u + uint(floor(LTFrame.z * 0.024));
    c += grainNoise(uvec2(pixel), tick) * amount * 0.10;
    if (amount > 0.12) {
        float tape = smoothstep(0.12, 0.75, amount);
        vec2 grid = vec2(320, 480);
        uvec2 cell = LTScreen.w > 0.0 ? uvec2(q * grid)
                   : uvec2((pixel - LTArea.xy) * grid) / uvec2(LTArea.zw);
        uvec2 pair = cell / uvec2(2u, 1u);
        vec3 yc = toYC(c);
        yc.x += tape * (grainNoise(cell, tick + 101u) * 0.065
                       + grainNoise(uvec2(0u, cell.y), tick + 401u) * 0.012);
        yc.yz += tape * vec2(grainNoise(pair, tick + 211u), grainNoise(pair, tick + 307u)) * 0.055;
        c = fromYC(yc);
    }
    return c;
}
void main() {
    // All layout, CRT and grain math has a top-left origin. A GL back-buffer
    // copy, unlike a DXGI upload, has row zero at the bottom of the texture.
    vec2 pixel = vec2(gl_FragCoord.x, LTFrame.y - gl_FragCoord.y);
    vec2 local = pixel - LTArea.xy;
    vec2 q = local / LTArea.zw;
    frag = vec4(0.0, 0.0, 0.0, 1.0);
    if (any(lessThan(q, vec2(0))) || any(greaterThanEqual(q, vec2(1)))) return;
    float radius = LTScreen.x;
    vec2 edge = abs(local - LTArea.zw * 0.5) - LTArea.zw * 0.5 + radius;
    float dist = length(max(edge, 0.0)) + min(max(edge.x, edge.y), 0.0) - radius;
    float coverage = radius > 0.0 ? 1.0 - smoothstep(-0.75, 0.75, dist) : 1.0;
    if (coverage <= 0.0) return;
    vec2 centered = q * 2.0 - 1.0;
    if (LTScreen.w > 0.0) {
        q = (centered * (1.0 + LTScreen.w * 0.09 * dot(centered, centered)) + 1.0) * 0.5;
        if (any(lessThan(q, vec2(0))) || any(greaterThan(q, vec2(1)))) return;
    }
    vec2 uv = LTSourceUV.xy + q * LTSourceUV.zw;
    uv.y = 1.0 - uv.y;
    vec4 source = textureLod(frameTex, uv, 0.0);

    int preset = int(LTFrame.w);
    vec4 crt;    // scanlines, mask, bloom, softness
    vec3 signal; // vignette, bleed, grain
    if (preset == 0)      { crt = vec4(.12, .04,  .06, .08); signal = vec3(.10, 0,   0);   }
    else if (preset == 1) { crt = vec4(.62, .42,  .18, .10); signal = vec3(.24, 0,   0);   }
    else if (preset == 2) { crt = vec4(.16, .025, .44, .76); signal = vec3(.18, .12, .01); }
    else if (preset == 3) { crt = vec4(.14, .02,  .10, .20); signal = vec3(.14, .50, .24); }
    else                  { crt = vec4(.10, .015, .08, .28); signal = vec3(.16, .92, .62); }

    vec2 dx = vec2(1.0 / LTFrame.x, 0.0), dy = vec2(0.0, 1.0 / LTFrame.y);
    vec3 center = decodeSRGB(source.rgb);
    vec3 image = signal.y > 0.0 ? bleed(uv, dx, signal.y) : center;
    vec3 a = decodeSRGB(readSignal(uv - dx)), b = decodeSRGB(readSignal(uv + dx));
    vec3 c = decodeSRGB(readSignal(uv - dy)), d = decodeSRGB(readSignal(uv + dy));
    vec3 color = mix(image, (image * 4.0 + a + b + c + d) / 8.0, crt.w);
    if (preset == 2) {
        float softness = smoothstep(0.30, 0.90, crt.w);
        color = mix(color, softTV(uv, dx, image), softness);
        float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
        color = mix(color, vec3(luma), softness * 0.18);
        color = pow(max(color, 0.0), vec3(1.0 - softness * 0.08));
    }
    vec3 e = decodeSRGB(readSignal(uv - dx * 2.0)), f = decodeSRGB(readSignal(uv + dx * 2.0));
    vec3 glow = max(a - 0.65, 0.0) + max(b - 0.65, 0.0) + max(c - 0.65, 0.0)
              + max(d - 0.65, 0.0) + max(e - 0.65, 0.0) + max(f - 0.65, 0.0);
    color += glow * (crt.z / 12.0);
    if (crt.z > 0.20) {
        vec3 halo = max(center - 0.50, 0.0) * 0.40;
        halo += (max(a - 0.50, 0.0) + max(b - 0.50, 0.0)) * 0.22;
        halo += (max(e - 0.50, 0.0) + max(f - 0.50, 0.0)) * 0.08;
        color += halo * (crt.z - 0.20) * 0.20;
    }

    float classic = smoothstep(0.35, 0.60, crt.x);
    float rows = min(LTFrame.y * LTSourceUV.w, LTArea.w / 3.0);
    rows = mix(rows, min(rows, 240.0), classic);
    color *= 1.0 + crt.x * mix(0.22, 0.50, classic) * cos(q.y * rows * 6.283185307);
    float scale = mix(1.0, max(1.0, LTArea.w / 720.0), classic);
    int stripe = int(mod(floor(pixel.x / scale), 3.0));
    vec3 mask = vec3(-0.5);
    mask[stripe] = 1.0;
    color *= 1.0 + mask * crt.y * 0.24;
    color *= 1.0 - signal.x * 0.22 * smoothstep(0.35, 1.65, dot(centered, centered));
    color *= 1.0 - LTScreen.y * 0.20 * pow(max(abs(centered.x), abs(centered.y)), 8.0);
    color += vec3(.018, .023, .026) * LTScreen.y
           * pow(max(0.0, 1.0 - length((q - vec2(.32, .08)) * vec2(.75, 2.5))), 5.0);

    vec3 encoded = encodeSRGB(color);
    if (signal.z > 0.0) encoded = grain(encoded, pixel, q, signal.z);
    frag = vec4(clamp(encoded, 0.0, 1.0) * coverage, source.a);
}
)GLSL";
} // namespace lt
