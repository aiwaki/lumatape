#include "../direct_frame.h"
#include <algorithm>
#include <cstdio>

namespace {
static_assert(lt::generationMask == 0x7fffff00);
static_assert(lt::liveCommand(0x0000000100000155, 0x0000000200000155, 2)); // renewal
static_assert(lt::liveCommand(0xffffffff00000105, 0xffffffff00000105, 2)); // wrap
static_assert(!lt::liveCommand(0x105, 0x205, 1)); // new generation
static_assert(!lt::liveCommand(0x105, 0x115, 1)); // new layout
static_assert(!lt::liveCommand(0x105, 0x105, 601));
static_assert(!lt::liveCommand(0x15, 0x15, 1)); // missing generation
static_assert(!lt::liveCommand(0x80000105, 0x80000105, 1));

bool check(uint32_t w, uint32_t h, unsigned flags) {
    const auto f = lt::makeFrame(w, h, flags, 1.25f, 160.f);
    if (f.preset != int(flags % 8) - 1 || f.timeMs != 1250.f || f.white != 160.f ||
        f.width != w || f.height != h || f.areaH < 1 || f.areaW < 1) return false;
    const bool shaped = flags & 24;
    if (f.radius != (shaped ? .04f * std::min(f.areaW, f.areaH) : 0.f) ||
        f.glass != (shaped ? .15f : 0.f) || f.curvature != (flags & 16 ? .18f : 0.f))
        return false;
    const double aspect = (flags & 32) ? 4.0/3.0 : double(w)/h;
    const bool fit = !(flags & 192);
    const unsigned areaW = fit ? std::max(1u, std::min(w, unsigned(std::round(h*aspect)))) : w;
    const unsigned areaH = fit ? std::max(1u, std::min(h, unsigned(std::round(w/aspect)))) : h;
    if (f.areaW != areaW || f.areaH != areaH || f.x != (w-areaW)/2 || f.y != (h-areaH)/2)
        return false;
    const double ratio = (flags & 64) ? double(w)/h/aspect : 1.0;
    return std::abs(f.uvW - std::min(1.0, ratio)) < 1e-7 &&
           std::abs(f.uvH - std::min(1.0, 1.0/ratio)) < 1e-7 &&
           std::abs(f.u + f.uvW*.5 - .5) < 1e-7 && std::abs(f.v + f.uvH*.5 - .5) < 1e-7;
}
}

int main() {
    constexpr uint32_t sizes[][2] = {
        {1,1}, {1,32}, {32,1}, {320,200}, {321,201}, {640,480}, {960,720},
        {1280,1024}, {1920,1080}, {1080,1920}, {3440,1440}, {5120,1440}
    };
    unsigned count = 0;
    for (unsigned flags = 0; flags < 256; ++flags) {
        const unsigned preset = flags % 8, shape = (flags >> 3) % 4, scale = flags >> 6;
        const bool valid = preset >= 1 && preset <= 5 && shape <= 2 && scale <= 2;
        const unsigned command = 0x7fffff00u | flags;
        if (lt::liveCommand(command, command, 600) != valid) {
            std::fprintf(stderr, "Invalid command check %02x\n", flags);
            return 1;
        }
        if (!valid) continue;
        ++count;
        for (const auto& size : sizes) {
            if (!check(size[0], size[1], flags)) {
                std::fprintf(stderr, "Invalid mapping %ux%u flags %02x\n", size[0], size[1], flags);
                return 1;
            }
        }
    }
    std::printf("PASS %u valid flag combinations, %u rejected, %zu sizes\n",
                count, 256-count, sizeof(sizes)/sizeof(sizes[0]));
    return count == 90 ? 0 : 1;
}
