#include "display_color.h"
#include "capture_stop.h"
#include "hdr_swapchain.h"

#include <array>
#include <cstdio>
#include <vector>

namespace {
// A blocked RPC must not hang the window thread or start two workers.
void test_stop(HWND window) {
    lumatape::CaptureStop stop;
    struct Fixture {
        HWND hwnd;
        HANDLE gate;
        LONG starts = 0;
        bool replied = false;
    };
    winrt::handle gate{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    winrt::check_bool(!!gate);
    // Keep ownership even if the test fails while the worker is blocked.
    static Fixture f{window, gate.get()};
    const auto task = +[](void* data) -> unsigned {
        auto& state = *static_cast<Fixture*>(data);
        InterlockedIncrement(&state.starts);
        WaitForSingleObject(state.gate, 5000);
        return 0;
    };
    for (int i = 0; i < 2; ++i) {
        try {
            stop.run(task, &f, 20);
            throw std::runtime_error("Missing capture close timeout");
        } catch (const std::runtime_error&) {
            if (!stop.pending()) throw;
        }
    }
    SetEvent(gate.get());
    const auto end = GetTickCount64() + 2000;
    while (stop.pending() && GetTickCount64() < end) {
        Sleep(5);
        try { stop.run(task, &f); }
        catch (const std::runtime_error&) { if (!stop.pending()) throw; }
    }
    if (stop.pending() || f.starts != 1) throw std::runtime_error("Stop retry lost ownership");
    // A worker waiting for a synchronous reply must be able to finish.
    stop.run(+[](void* data) -> unsigned {
        auto& state = *static_cast<Fixture*>(data);
        DWORD_PTR reply = 0;
        state.replied = SendMessageTimeoutW(state.hwnd, WM_NULL, 0, 0, SMTO_BLOCK, 800, &reply) != 0;
        return 0;
    }, &f);
    if (!f.replied) throw std::runtime_error("Stop blocked synchronous window messages");
    std::puts("Capture stop timeout, single-worker retry and synchronous reply passed.");
}

void exercise(HWND window) {
    // A remote session may expose a software adapter first.
    winrt::com_ptr<IDXGIFactory1> factory;
    winrt::check_hresult(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void()));
    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11DeviceContext> context;
    HRESULT last = DXGI_ERROR_UNSUPPORTED;
    for (UINT i = 0;; ++i) {
        winrt::com_ptr<IDXGIAdapter1> adapter;
        const HRESULT result = factory->EnumAdapters1(i, adapter.put());
        if (result == DXGI_ERROR_NOT_FOUND) break;
        winrt::check_hresult(result);
        DXGI_ADAPTER_DESC1 desc{};
        winrt::check_hresult(adapter->GetDesc1(&desc));
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        std::printf("D3D11 adapter %u: %s\n", i, winrt::to_string(desc.Description).c_str());
        constexpr D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        last = D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION,
            device.put(), nullptr, context.put());
        if (SUCCEEDED(last)) break;
    }
    winrt::check_hresult(last);

    lumatape::HdrSwapchain output;
    auto frames = [&](UINT width, UINT height) {
        std::printf("Prepare %ux%u\n", width, height);
        output.prepare(device.get(), window, width, height);
        // Half floats (2.0, 0.5, 0.0, 1.0) include a highlight above reference white.
        using Pixel = std::array<uint16_t, 4>;
        const std::vector<Pixel> pixels(width * height, Pixel{0x4000, 0x3800, 0, 0x3c00});
        std::puts("Present CPU FP16");
        output.present(context.get(), nullptr, pixels.data(), false);
        std::puts("Present GPU FP16");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        const D3D11_SUBRESOURCE_DATA data{pixels.data(), width * 8, 0};
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(device->CreateTexture2D(&desc, &data, texture.put()));
        output.present(context.get(), texture.get(), nullptr, true);
        winrt::check_hresult(device->GetDeviceRemovedReason());
    };
    frames(64, 64);
    frames(96, 48);
    std::puts("Close and reopen on the same HWND");
    output.close();
    frames(64, 64);
    output.close();
}
} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    HWND window = nullptr;
    try {
        winrt::init_apartment();
        try {
            // The primary display contains the desktop origin.
            const auto color = lumatape::display_color({0, 0, 1, 1});
            std::printf("Primary: %s, white_milli=%u\n", color.hdr ? "HDR" : "SDR", color.white_milli);
        } catch (const std::exception& e) {
            std::printf("Primary mode unavailable: %s\n", e.what());
        }
        window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT, L"STATIC", L"LumaTape HDR smoke",
            WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) winrt::throw_last_error();
        test_stop(window);
        exercise(window);
        winrt::check_bool(DestroyWindow(window));
        winrt::uninit_apartment();
        std::puts("Hidden scRGB presentation passed. Visible HDR output was not tested.");
        return 0;
    } catch (const winrt::hresult_error& e) {
        std::fprintf(stderr, "HDR smoke failed: HRESULT 0x%08X %s\n",
            static_cast<unsigned>(e.code().value), winrt::to_string(e.message()).c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "HDR smoke failed: %s\n", e.what());
    }
    if (window) DestroyWindow(window);
    return 1;
}
