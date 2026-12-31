// Cooperative D3D11 client. Only operates on the swap chain it creates.
#include "lumatape_d3d11.h"
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace {
constexpr int unavailable = 77;
constexpr UINT width = 960, height = 720;
constexpr DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr LT11Preset presets[] = {LT11_SUBTLE_CRT, LT11_CRT_CLASSIC, LT11_SOFT_TV, LT11_VHS_LIGHT, LT11_VHS_TAPE};

struct Options {
    bool smoke = false, exclusive = false, controlled = false, untitled = false;
    unsigned seconds = 15;
};

bool parse(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--smoke") options.smoke = true;
        else if (arg == "--exclusive") options.exclusive = true;
        else if (arg == "--controlled") options.controlled = true;
        else if (arg == "--untitled") options.untitled = true;
        else if (arg == "--seconds" && i + 1 < argc) {
            const std::string_view duration(argv[++i]);
            auto result = std::from_chars(duration.data(), duration.data() + duration.size(), options.seconds);
            if (result.ec != std::errc{} || result.ptr != duration.data() + duration.size() ||
                options.seconds < 1 || options.seconds > 60) return false;
        } else return false;
    }
    return !(options.smoke && (options.exclusive || options.controlled));
}

struct Failure {
    const char* stage;
    HRESULT hr;
    int code;
};
void check(HRESULT hr, const char* stage) {
    // Success statuses such as MODE_CHANGE_IN_PROGRESS are not a completed transition.
    if (hr != S_OK) {
        const bool skip = hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE || hr == DXGI_STATUS_OCCLUDED ||
                          hr == DXGI_STATUS_MODE_CHANGE_IN_PROGRESS;
        throw Failure{stage, hr, skip ? unavailable : 1};
    }
}
void require(bool ok, const char* stage) {
    if (!ok) throw Failure{stage, E_FAIL, 1};
}
LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_CLOSE || (msg == WM_KEYDOWN && w == VK_ESCAPE)) {
        PostQuitMessage(0); // Restore windowed DXGI before destroying the HWND.
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}
bool pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

struct Client {
    HWND window = nullptr;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> chain;
    std::unique_ptr<LT11Effect, decltype(&LT11Destroy)> effect{nullptr, LT11Destroy};
    bool attempted = false;
    UINT w = 0, h = 0;
    ComPtr<ID3D11Texture2D> scene;

    ~Client() {
        effect.reset();
        if (context) context->ClearState();
        if (attempted) chain->SetFullscreenState(FALSE, nullptr);
        chain.Reset();
        if (window) DestroyWindow(window);
    }

    void open(bool quiet, bool untitled) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = procedure;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"LumaTapeD3D11TestCard";
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        require(RegisterClassW(&cls) != 0, "RegisterClass");
        RECT r{0, 0, width, height};
        require(AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE), "AdjustWindowRect");
        window = CreateWindowW(cls.lpszClassName, untitled ? L"" : L"LumaTape D3D11 test card", WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
            cls.hInstance, nullptr);
        require(window != nullptr, "CreateWindow");

        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        // RDP may list a software adapter first. Never silently report WARP as a GPU pass.
        for (UINT n = 0;; ++n) {
            ComPtr<IDXGIAdapter1> adapter;
            const auto hr = factory->EnumAdapters1(n, &adapter);
            if (hr == DXGI_ERROR_NOT_FOUND) throw Failure{"no D3D11 GPU", hr, unavailable};
            check(hr, "EnumAdapters1");
            DXGI_ADAPTER_DESC1 desc{};
            check(adapter->GetDesc1(&desc), "GetDesc1");
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            constexpr auto level = D3D_FEATURE_LEVEL_11_0;
            const auto status = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION,
                &device, nullptr, &context);
            std::printf("device vendor=%04X id=%04X hr=%08lX\n", desc.VendorId, desc.DeviceId, status);
            if (status == DXGI_ERROR_UNSUPPORTED) continue;
            check(status, "D3D11CreateDevice");
            break;
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        // Start windowed. No ALLOW_MODE_SWITCH, ResizeTarget or display-mode writes.
        check(factory->CreateSwapChainForHwnd(device.Get(), window, &desc, nullptr, nullptr, &chain),
              "CreateSwapChainForHwnd");
        check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "MakeWindowAssociation");
        LT11Effect* created = nullptr;
        check(LT11Create(device.Get(), &created), "LT11Create");
        effect.reset(created);
        require(created != nullptr, "null effect");
        ShowWindow(window, quiet ? SW_SHOWNOACTIVATE : SW_SHOW);
        UpdateWindow(window);
    }

    void verify(bool expected) {
        BOOL fullscreen = FALSE;
        check(chain->GetFullscreenState(&fullscreen, nullptr), "GetFullscreenState");
        if ((fullscreen != FALSE) != expected)
            throw Failure{"DXGI state changed", E_FAIL, expected ? unavailable : 1};
    }

    void resize(UINT x, UINT y) {
        context->ClearState();
        scene.Reset();
        // Keep the effect alive across ResizeBuffers. A leaked RTV breaks this call.
        check(chain->ResizeBuffers(0, x, y, DXGI_FORMAT_UNKNOWN, 0), "ResizeBuffers");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        check(chain->GetDesc1(&desc), "GetDesc1");
        w = desc.Width;
        h = desc.Height;
        require(w && h && (!x || w == x) && (!y || h == y), "unexpected back-buffer size");
        std::printf("resized width=%u height=%u\n", w, h);
    }

    void transition(bool enter) {
        context->ClearState();
        if (enter) attempted = true;
        const auto hr = chain->SetFullscreenState(enter ? TRUE : FALSE, nullptr);
        std::printf("SetFullscreenState request=%d hr=%08lX\n", enter, hr);
        check(hr, "SetFullscreenState");
        verify(enter);
        resize(0, 0); // Mandatory after a flip-model transition and before Present.
        verify(enter);
        std::printf("GetFullscreenState verified=%d\n", enter);
        if (!enter) attempted = false;
    }

    // Broad color bars, a grid and a grey staircase expose different effects.
    void makeScene() {
        using Pixel = std::array<unsigned char, 4>;
        std::vector<Pixel> pixels(size_t(w) * h);
        for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) {
            const auto bar = x * 8 / w;
            const auto grey = static_cast<unsigned char>(x * 16 / w * 17);
            Pixel c{grey, grey, grey, 255};
            if (y * 5 < h) {
                c[0] = (bar & 2) ? 8 : 242;
                c[1] = (bar & 4) ? 8 : 242;
                c[2] = (bar & 1) ? 8 : 242;
            } else if (y * 5 < h * 4) {
                c[0] = static_cast<unsigned char>(40 + 180 * x / w);
                c[1] = static_cast<unsigned char>(55 + 180 * y / h);
                c[2] = static_cast<unsigned char>(230 - 180 * x / w);
                if (x % 32 == 0 || y % 32 == 0) c = {24, 24, 24, 255};
            }
            pixels[size_t(y) * w + x] = c;
        }
        D3D11_TEXTURE2D_DESC desc{w,h,1,1,format,{1,0},D3D11_USAGE_DEFAULT,0,0,0};
        D3D11_SUBRESOURCE_DATA data{pixels.data(), w * 4, 0};
        check(device->CreateTexture2D(&desc, &data, &scene), "scene texture");
    }

    using Samples = std::vector<unsigned char>;
    Samples sample(ID3D11Texture2D* source) {
        // GPU readback only for acceptance checks. Respect staging row pitch.
        const UINT rows = std::min(h, 16u);
        D3D11_TEXTURE2D_DESC desc{w,rows,1,1,format,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&desc, nullptr, &staging), "staging texture");
        UINT y = (h - rows) / 2;
        D3D11_BOX box{0,y,0,w,y+rows,1};
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &box);
        Samples result(w * 4 * rows);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "readback");
        for (UINT i = 0; i < rows; ++i)
            std::copy_n(static_cast<const unsigned char*>(mapped.pData) + i * mapped.RowPitch,
                        w * 4, result.data() + i * w * 4);
        context->Unmap(staging.Get(), 0);
        return result;
    }

    static void compare(const Samples& raw, const Samples& output, bool enabled) {
        unsigned changed = 0, low = 255, high = 0;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (i % 4 == 3) require(raw[i] == output[i], "alpha changed");
            else {
                if (raw[i] != output[i]) ++changed;
                low = std::min<unsigned>(low, output[i]);
                high = std::max<unsigned>(high, output[i]);
            }
        }
        std::printf("pixels enabled=%d channels_changed=%u range=%u..%u\n", enabled, changed, low, high);
        require(high - low > 50, "flat or black frame");
        require(enabled ? changed > raw.size() / 100 : changed == 0, "effect or bypass mismatch");
    }

    int lastActive = -1;
    unsigned processed = 0, bypassed = 0;
    Samples frame(const Options& opt, const LT11Settings& settings, bool useDefaults = false) {
        const bool first = !scene;
        if (first) makeScene();
        ComPtr<ID3D11Texture2D> buffer;
        check(chain->GetBuffer(0, IID_PPV_ARGS(&buffer)), "GetBuffer");
        context->CopyResource(buffer.Get(), scene.Get());
        ComPtr<ID3D11RenderTargetView> target;
        check(device->CreateRenderTargetView(buffer.Get(), nullptr, &target), "render target");
        auto* view = target.Get();
        context->OMSetRenderTargets(1, &view, nullptr);
        const D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0.1f, 0.9f};
        context->RSSetViewports(1, &viewport);
        verify(opt.exclusive);
        const auto rendered = opt.controlled ?
            LT11RenderAuto(effect.get(), chain.Get(), settings.seconds) :
            LT11Render(effect.get(), chain.Get(), useDefaults ? nullptr : &settings);
        const bool active = rendered == S_OK;
        Samples result;
        const bool probe = first || opt.smoke || int(active) != lastActive;
        bool restored = true;
        if (probe) {
            UINT count = 1;
            D3D11_VIEWPORT actual{};
            ComPtr<ID3D11RenderTargetView> bound;
            context->OMGetRenderTargets(1, &bound, nullptr);
            context->RSGetViewports(&count, &actual);
            restored = bound.Get() == target.Get() && count == 1 &&
                actual.Width == viewport.Width && actual.Height == viewport.Height &&
                actual.MinDepth == viewport.MinDepth && actual.MaxDepth == viewport.MaxDepth;
            result = sample(buffer.Get());
        }
        const auto presented = chain->Present(1, 0);
        if (opt.controlled) LT11Presented(effect.get(), chain.Get(), presented);
        check(presented, "Present");
        verify(opt.exclusive);
        if (!(opt.controlled && rendered == S_FALSE)) check(rendered, "LT11Render");
        if (probe) {
            std::printf("presented dxgi_fullscreen=%d controlled=%d preset=%d hr=%08lX\n",
                        opt.exclusive, opt.controlled, opt.controlled ? -1 : int(settings.preset), rendered);
            require(restored, "render state changed");
            compare(sample(scene.Get()), result, active);
        }
        lastActive = int(active);
        active ? ++processed : ++bypassed;
        return result;
    }

    void rejectedFrames() {
        ComPtr<ID3D11Texture2D> back;
        check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "test back buffer");
        context->CopyResource(back.Get(), scene.Get());
        const auto initial = sample(back.Get());
        const auto rejected = [&](LT11Settings config, HRESULT expected) {
            require(LT11Render(effect.get(), chain.Get(), &config) == expected, "wrong validation result");
        };
        rejected({LT11Preset(-1)}, E_INVALIDARG);
        rejected({LT11Preset(5)}, E_INVALIDARG);
        rejected({LT11_VHS_TAPE, -0.5f}, E_INVALIDARG);
        rejected({LT11_VHS_TAPE, std::numeric_limits<float>::quiet_NaN()}, E_INVALIDARG);
        rejected({LT11_VHS_TAPE, 0, false, LT11Color(3)}, E_INVALIDARG);
        for (auto white : {0.f, 10001.f, std::numeric_limits<float>::infinity()})
            rejected({LT11_VHS_TAPE, 0, false, LT11_SDR, white}, E_INVALIDARG);
        for (auto color : {LT11_HDR10, LT11_SCRGB})
            rejected({LT11_VHS_TAPE, 0, false, color}, DXGI_ERROR_UNSUPPORTED);
        require(LT11Render(nullptr, chain.Get(), nullptr) == E_POINTER, "null effect accepted");
        require(LT11Render(effect.get(), nullptr, nullptr) == E_POINTER, "null chain accepted");
        HRESULT threaded = S_OK;
        std::thread worker([&] { threaded = LT11Render(effect.get(), chain.Get(), nullptr); });
        worker.join();
        require(threaded == RPC_E_WRONG_THREAD, "render accepted a foreign thread");
        require(sample(back.Get()) == initial, "rejected frame modified the image");
        std::puts("rejected invalid settings, nulls, mismatched encodings and foreign thread");
    }

    // Both HDR paths run against real GPU buffers. This composition swap chain
    // is never attached to a visual or presented. No display settings change.
    void hdr(LT11Color color) {
        const bool pq = color == LT11_HDR10;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = 128;
        desc.Height = 96;
        desc.Format = pq ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        ComPtr<IDXGISwapChain1> hdrChain;
        check(factory->CreateSwapChainForComposition(device.Get(), &desc, nullptr, &hdrChain), "HDR surface");
        ComPtr<ID3D11Texture2D> back, staging;
        check(hdrChain->GetBuffer(0, IID_PPV_ARGS(&back)), "HDR back buffer");
        ComPtr<ID3D11RenderTargetView> view;
        check(device->CreateRenderTargetView(back.Get(), nullptr, &view), "HDR render target");
        D3D11_TEXTURE2D_DESC read{desc.Width, desc.Height, 1, 1, desc.Format, {1,0},
            D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        check(device->CreateTexture2D(&read, nullptr, &staging), "HDR staging texture");
        for (auto preset : presets) {
            // Neutral patches at 10, 200 and 1000 nits in ST 2084 or linear scRGB.
            const std::array<float, 3> levels = pq ? std::array{.299699f,.579133f,.751827f}
                                                   : std::array{.125f,2.5f,12.5f};
            float previous = 0;
            for (float level : levels) {
                const float patch[] = {level, level, level, 1};
                context->ClearRenderTargetView(view.Get(), patch);
                const LT11Settings config{preset, .25f, false, color};
                check(LT11Render(effect.get(), hdrChain.Get(), &config), "HDR render");
                context->CopyResource(staging.Get(), back.Get());
                D3D11_MAPPED_SUBRESOURCE map{};
                check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "HDR readback");
                bool valid = true;
                float minRed = 10000, maxRed = -10000, sumRed = 0;
                for (UINT y = 0; y < desc.Height; ++y) {
                    const auto* row = static_cast<const unsigned char*>(map.pData) + y * map.RowPitch;
                    for (UINT x = 0; x < desc.Width; ++x) {
                        float red = 0;
                        if (pq) {
                            const auto pixel = reinterpret_cast<const uint32_t*>(row)[x];
                            valid &= (pixel >> 30) == 3;
                            red = float(pixel & 1023) / 1023.f;
                        } else {
                            const auto* pixel = reinterpret_cast<const uint16_t*>(row) + 4 * x;
                            valid &= pixel[3] == 0x3c00;
                            for (int i = 0; i < 3; ++i) valid &= (pixel[i] & 0x7c00) != 0x7c00;
                            // Positive normal half-floats are expected for these neutral patches.
                            const auto exponent = int(pixel[0] >> 10);
                            valid &= exponent > 0 && exponent < 31;
                            red = std::ldexp(float(1024 + (pixel[0] & 1023)), exponent - 25);
                        }
                        minRed = std::min(minRed, red);
                        maxRed = std::max(maxRed, red);
                        sumRed += red;
                    }
                }
                context->Unmap(staging.Get(), 0);
                const float mean = sumRed / float(desc.Width * desc.Height);
                require(valid && minRed < maxRed, "invalid, bypassed or flat HDR image");
                require(mean > previous && std::abs(mean - level) < level * (pq ? .15f : .45f),
                        "HDR luminance clipped or scaled incorrectly");
                previous = mean;
            }
            std::printf("offscreen %s preset=%d patches=3 highlight=%.3f\n",
                        pq ? "HDR10" : "scRGB", int(preset), previous);
        }
    }

    void smoke(const Options& opt) {
        resize(width, height);
        std::vector<Samples> results;
        for (auto preset : presets) {
            if (!pump()) throw Failure{"cancelled", E_ABORT, 1};
            const auto pixels = frame(opt, {preset});
            require(std::find(results.begin(), results.end(), pixels) == results.end(),
                    "two presets produced identical pixels");
            results.push_back(pixels);
        }
        require(frame(opt, {}, true) == results.back(), "default is not VHS Tape");
        rejectedFrames();
        hdr(LT11_SCRGB);
        hdr(LT11_HDR10);
        resize(641, 479);
        frame(opt, {LT11_VHS_TAPE, 0.125f, true});
        resize(width, height);
        require(frame(opt, {}) == results.back(), "resize changed same-input output");
    }

    void run(const Options& opt) {
        open(opt.smoke, opt.untitled);
        verify(false);
        if (opt.smoke) {
            smoke(opt);
        } else {
            if (!pump()) throw Failure{"cancelled", E_ABORT, 1};
            if (opt.exclusive) transition(true);
            const auto start = GetTickCount64();
            while (GetTickCount64() - start < opt.seconds * 1000ull && pump()) {
                verify(opt.exclusive);
                RECT rect{};
                require(GetClientRect(window, &rect), "GetClientRect");
                if (IsIconic(window) || !rect.right || !rect.bottom) {
                    Sleep(15);
                    continue;
                }
                if (w != UINT(rect.right) || h != UINT(rect.bottom))
                    resize(UINT(rect.right), UINT(rect.bottom));
                frame(opt, {LT11_VHS_TAPE, float(GetTickCount64() - start) * 0.001f});
            }
            if (opt.exclusive) transition(false);
        }
        verify(false);
        std::printf("summary processed=%u bypassed=%u dxgi_windowed=1\n", processed, bypassed);
        require(processed != 0, "no enabled frame was presented");
    }

    // Also called if the test failed in the middle of a transition.
    bool restore() noexcept {
        if (!attempted) return true;
        context->ClearState();
        BOOL fullscreen = TRUE;
        auto hr = chain->GetFullscreenState(&fullscreen, nullptr);
        if (hr != S_OK || fullscreen) {
            hr = chain->SetFullscreenState(FALSE, nullptr);
            if (hr == S_OK) hr = chain->GetFullscreenState(&fullscreen, nullptr);
        }
        std::printf("restore hr=%08lX dxgi_windowed=%d\n", hr, !fullscreen);
        attempted = hr != S_OK || fullscreen;
        return !attempted;
    }
};
} // namespace

int main(int argc, char** argv) {
    Options opts;
    if (!parse(argc, argv, opts)) {
        std::puts("Usage: lumatape_d3d11_testcard [--smoke | [--controlled] [--exclusive]] [--untitled] [--seconds 1..60]");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool remote = GetSystemMetrics(SM_REMOTESESSION) != 0;
    if (opts.untitled) std::puts("window caption empty");
    std::printf("start exclusive=%d controlled=%d remote=%d smoke=%d\n",
                opts.exclusive, opts.controlled, remote, opts.smoke);
    Client client;
    int status = 0;
    try {
        client.run(opts);
        if (remote && opts.exclusive) {
            std::puts("Remote DXGI is not a physical display verification.");
            status = unavailable;
        }
    } catch (const Failure& error) {
        std::printf("stage=%s hr=%08lX\n", error.stage, error.hr);
        status = error.code;
    } catch (...) {
        std::puts("Unexpected exception.");
        status = 1;
    }
    if (!client.restore()) status = 1;
    std::puts(status == 0 ? "PASS" : status == unavailable ? "UNAVAILABLE" : "FAIL");
    return status;
}
