#pragma once

#include <windows.h>
#include <dxgi1_6.h>
#include <winrt/base.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace lumatape {

struct DisplayColor {
    bool hdr = false;
    uint32_t white_milli = 1000;
};

namespace color_detail {
enum class Mode { unknown, sdr, hdr };

// Advanced Color also covers SDR with automatic color management. Only
// activeColorMode describes what Windows is currently compositing.
constexpr Mode classify(DISPLAYCONFIG_ADVANCED_COLOR_MODE mode) {
    switch (mode) {
    case DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR:
    case DISPLAYCONFIG_ADVANCED_COLOR_MODE_WCG: return Mode::sdr;
    case DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR: return Mode::hdr;
    default: return Mode::unknown;
    }
}
constexpr Mode classify(DXGI_COLOR_SPACE_TYPE space) {
    switch (space) {
    case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709: return Mode::sdr;
    case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020: return Mode::hdr;
    default: return Mode::unknown;
    }
}
static_assert(classify(DISPLAYCONFIG_ADVANCED_COLOR_MODE_SDR) == Mode::sdr &&
    classify(DISPLAYCONFIG_ADVANCED_COLOR_MODE_WCG) == Mode::sdr &&
    classify(DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR) == Mode::hdr &&
    classify(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709) == Mode::sdr &&
    classify(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) == Mode::hdr &&
    classify(DXGI_COLOR_SPACE_CUSTOM) == Mode::unknown);

[[noreturn]] inline void unknown(const char* detail) {
    throw std::runtime_error(std::string("Cannot determine source display color mode: ") + detail);
}

struct Monitor {
    HMONITOR handle;
    std::wstring name;
    int64_t area;
};

struct MonitorList {
    RECT client;
    std::vector<Monitor> items;
};

inline BOOL CALLBACK collect(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto& result = *reinterpret_cast<MonitorList*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return FALSE;
    RECT overlap{};
    if (!IntersectRect(&overlap, &result.client, &info.rcMonitor)) return TRUE;
    const auto area = static_cast<int64_t>(overlap.right - overlap.left) * (overlap.bottom - overlap.top);
    try { result.items.push_back({monitor, info.szDevice, area}); }
    catch (...) { return FALSE; } // never unwind through user32
    return TRUE;
}

// Older Windows builds may not accept GET_ADVANCED_COLOR_INFO_2. If the
// legacy bit is set, DXGI can still tell active PQ from SDR (including WCG).
// Match the exact output, never the default adapter's first monitor.
inline Mode dxgi_mode(const Monitor& monitor) {
    winrt::com_ptr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void()))) return Mode::unknown;
    for (UINT i = 0;; ++i) {
        winrt::com_ptr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, adapter.put()))) return Mode::unknown;
        for (UINT j = 0;; ++j) {
            winrt::com_ptr<IDXGIOutput> output;
            const auto result = adapter->EnumOutputs(j, output.put());
            if (result == DXGI_ERROR_NOT_FOUND) break;
            if (FAILED(result)) return Mode::unknown;
            const auto output6 = output.try_as<IDXGIOutput6>();
            DXGI_OUTPUT_DESC1 desc{};
            if (output6 && SUCCEEDED(output6->GetDesc1(&desc)) && desc.AttachedToDesktop &&
                desc.Monitor == monitor.handle && monitor.name == desc.DeviceName)
                return classify(desc.ColorSpace);
        }
    }
}

template<typename T, typename Path>
LONG query(T& data, DISPLAYCONFIG_DEVICE_INFO_TYPE type, const Path& path) {
    data.header = {type, sizeof(T), path.adapterId, path.id};
    return DisplayConfigGetDeviceInfo(&data.header);
}

inline Mode active_mode(const DISPLAYCONFIG_PATH_TARGET_INFO& target, const Monitor& monitor) {
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 current{};
    if (query(current, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, target) == ERROR_SUCCESS)
        return classify(current.activeColorMode);
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO legacy{};
    if (query(legacy, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, target) == ERROR_SUCCESS &&
        !legacy.advancedColorEnabled) return Mode::sdr;
    return dxgi_mode(monitor);
}

struct Selection {
    DisplayColor color;
    int64_t hdr_area = -1;
    // Keep on-screen highlights intact whenever any intersecting display
    // needs HDR. Effects use white from the largest HDR intersection.
    constexpr void add_hdr(int64_t area, uint32_t white) {
        if (area > hdr_area || (area == hdr_area && white > color.white_milli)) {
            hdr_area = area;
            color = {true, white};
        }
    }
};
static_assert([] {
    Selection s{};
    if (s.color.hdr) return false;
    s.add_hdr(23, 1000);
    s.add_hdr(210, 2500);
    s.add_hdr(3, 3000);
    return s.color.hdr && s.color.white_milli == 2500;
}());
} // namespace color_detail

inline DisplayColor display_color(const RECT& client) {
    using namespace color_detail;
    MonitorList monitors{client, {}};
    if (!EnumDisplayMonitors(nullptr, &client, collect, reinterpret_cast<LPARAM>(&monitors)) || monitors.items.empty())
        unknown("no visible monitor");
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG status = ERROR_INSUFFICIENT_BUFFER;
    for (int attempt = 0; attempt < 3 && status == ERROR_INSUFFICIENT_BUFFER; ++attempt) {
        UINT32 path_count = 0, mode_count = 0;
        status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count);
        if (status != ERROR_SUCCESS) break;
        paths.resize(path_count);
        modes.resize(mode_count);
        status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr);
        if (status == ERROR_SUCCESS) paths.resize(path_count);
    }
    Selection selection{};
    for (const auto& monitor : monitors.items) {
        bool matched = false;
        if (status == ERROR_SUCCESS) {
            for (const auto& path : paths) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                if (query(source, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, path.sourceInfo) != ERROR_SUCCESS ||
                    monitor.name != source.viewGdiDeviceName) continue;
                matched = true;
                const auto mode = active_mode(path.targetInfo, monitor);
                if (mode == Mode::unknown) unknown("unknown active color space");
                if (mode == Mode::hdr) {
                    DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
                    if (query(white, DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, path.targetInfo) != ERROR_SUCCESS ||
                        !white.SDRWhiteLevel) white.SDRWhiteLevel = 1000; // scRGB reference white
                    selection.add_hdr(monitor.area, white.SDRWhiteLevel);
                }
            }
        }
        // Some remote sessions do not expose a DisplayConfig path.
        if (!matched) {
            const auto mode = dxgi_mode(monitor);
            if (mode == Mode::unknown) unknown("no matching active output");
            if (mode == Mode::hdr) selection.add_hdr(monitor.area, 1000);
        }
    }
    return selection.color;
}
} // namespace lumatape
