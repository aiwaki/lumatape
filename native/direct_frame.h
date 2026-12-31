#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace lt {
// HWND protocol v2: the command low byte describes the entire image. The
// result low byte contains only a status; both carry the same generation.
constexpr uint32_t generationMask = 0x7fffff00u;
constexpr uint32_t presetMask = 7u, roundedCRT = 8u, convexCRT = 16u;
constexpr uint32_t dar43 = 32u, crop = 64u, stretch = 128u, commandMask = 255u;

constexpr bool validFlags(uint32_t flags) {
    const unsigned preset = flags & presetMask;
    return flags <= commandMask && preset >= 1 && preset <= 5 &&
           (flags & (roundedCRT | convexCRT)) != (roundedCRT | convexCRT) &&
           (flags & (crop | stretch)) != (crop | stretch);
}

// Renewals update only the timestamp. A changed target, generation or
// layout invalidates the read. The unsigned timestamp wraps every 49 days.
constexpr bool liveCommand(uint64_t before, uint64_t after, uint32_t now) {
    return uint32_t(before) == uint32_t(after) && (after & generationMask) &&
           !(after & 0x80000000u) && validFlags(uint32_t(after) & commandMask) &&
           now - uint32_t(after >> 32) <= 600;
}

// Four 16-byte registers shared by D3D9, D3D11/12 and Vulkan. SM3 compiles
// the preset into each shader, so it leaves the fourth word of c0 unused.
struct Frame {
    float width, height, timeMs;
    int32_t preset;
    float radius, glass, white, curvature;
    float x, y, areaW, areaH;
    float u, v, uvW, uvH;
};
static_assert(sizeof(Frame) == 64 && offsetof(Frame, radius) == 16 &&
              offsetof(Frame, x) == 32 && offsetof(Frame, u) == 48);

// Match geometry.Layout with source and output equal to the swap chain.
// Round Fit to physical pixels. An odd spare pixel goes on the right/bottom.
inline Frame makeFrame(uint32_t width, uint32_t height, uint32_t flags, float seconds,
                       float white = 203.f) {
    const float w = float(width), h = float(height);
    Frame f{w, h, std::fmod(seconds, 86400.f) * 1000.f, int32_t(flags & presetMask) - 1,
            0, 0, white, 0, 0, 0, w, h, 0, 0, 1, 1};
    if ((flags & dar43) && !(flags & stretch)) {
        const uint64_t wide = uint64_t(width) * 3, tall = uint64_t(height) * 4;
        if (flags & crop) {
            if (wide > tall) {
                f.uvH = float(double(tall) / double(wide));
                f.v = (1.f - f.uvH) * 0.5f;
            } else {
                f.uvW = float(double(wide) / double(tall));
                f.u = (1.f - f.uvW) * 0.5f;
            }
        } else if (wide > tall) {
            const auto inner = uint32_t((tall + 1) / 3);
            f.x = float((width - inner) / 2);
            f.areaW = float(inner);
        } else {
            const auto inner = uint32_t((wide + 2) / 4);
            f.y = float((height - inner) / 2);
            f.areaH = float(inner);
        }
    }
    if (flags & (roundedCRT | convexCRT)) {
        f.radius = .04f * (f.areaW < f.areaH ? f.areaW : f.areaH);
        f.glass = .15f;
        if (flags & convexCRT) f.curvature = .18f;
    }
    return f;
}
} // namespace lt
