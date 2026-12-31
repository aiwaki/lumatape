// Cooperative D3D12 client. Only operates on the swap chain it creates.
#include "lumatape_d3d12.h"
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string_view>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace {
constexpr int unavailable = 77;
constexpr UINT width = 960, height = 720;
constexpr DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr LT11Preset presets[] = {LT11_SUBTLE_CRT, LT11_CRT_CLASSIC, LT11_SOFT_TV, LT11_VHS_LIGHT, LT11_VHS_TAPE};

struct Options {
    bool smoke = false, exclusive = false, controlled = false, untitled = false, fallback = false;
    unsigned seconds = 15;
};

bool parse(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--smoke") options.smoke = true;
        else if (arg == "--exclusive") options.exclusive = true;
        else if (arg == "--controlled") options.controlled = true;
        else if (arg == "--fallback") options.fallback = true;
        else if (arg == "--untitled") options.untitled = true;
        else if (arg == "--seconds" && i + 1 < argc) {
            const std::string_view duration(argv[++i]);
            auto result = std::from_chars(duration.data(), duration.data() + duration.size(), options.seconds);
            if (result.ec != std::errc{} || result.ptr != duration.data() + duration.size() ||
                options.seconds < 1 || options.seconds > 60) return false;
        } else return false;
    }
    return !(options.smoke && (options.exclusive || options.controlled)) &&
           (!options.fallback || (options.controlled && !options.exclusive));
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
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtv;
    ComPtr<IDXGISwapChain3> chain;
    ComPtr<ID3D12Resource> staging;
    std::unique_ptr<LT12Effect, decltype(&LT12Destroy)> effect{nullptr, LT12Destroy};
    HANDLE event = nullptr;
    UINT64 serial = 0;
    bool attempted = false;
    UINT w = 0, h = 0, pitch = 0, rows = 0;
    int lastActive = -1;
    unsigned refused = 0;
    ULONGLONG refusalTime = 0;
    bool replaced = false;
    unsigned processed = 0, bypassed = 0;

    // Serialize this verification client only. The renderer does not wait or read back.
    HRESULT drain() {
        if (!queue || !fence || !event) return S_OK;
        const auto hr = queue->Signal(fence.Get(), ++serial);
        if (FAILED(hr)) return hr;
        if (fence->GetCompletedValue() < serial) {
            const auto armed = fence->SetEventOnCompletion(serial, event);
            if (FAILED(armed)) return armed;
            if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0) return DXGI_ERROR_WAIT_TIMEOUT;
        }
        if (fence->GetCompletedValue() < serial) return E_FAIL;
        return device->GetDeviceRemovedReason();
    }
    ~Client() {
        drain();
        effect.reset();
        if (attempted) chain->SetFullscreenState(FALSE, nullptr);
        chain.Reset();
        if (event) CloseHandle(event);
        if (window) DestroyWindow(window);
    }

    void open(bool quiet, bool untitled) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = procedure;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"LumaTapeD3D12TestCard";
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        require(RegisterClassW(&cls) != 0, "RegisterClass");
        RECT r{0, 0, width, height};
        require(AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE), "AdjustWindowRect");
        window = CreateWindowW(cls.lpszClassName, untitled ? L"" : L"LumaTape D3D12 test card", WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
            cls.hInstance, nullptr);
        require(window != nullptr, "CreateWindow");

        ComPtr<IDXGIFactory2> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        for (UINT n = 0;; ++n) {
            ComPtr<IDXGIAdapter1> adapter;
            const auto hr = factory->EnumAdapters1(n, &adapter);
            if (hr == DXGI_ERROR_NOT_FOUND) throw Failure{"no D3D12 GPU", hr, unavailable};
            check(hr, "EnumAdapters1");
            DXGI_ADAPTER_DESC1 desc{};
            check(adapter->GetDesc1(&desc), "GetDesc1");
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            const auto status = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
            std::printf("device vendor=%04X id=%04X hr=%08lX\n", desc.VendorId, desc.DeviceId, status);
            if (status == DXGI_ERROR_UNSUPPORTED) continue;
            check(status, "D3D12CreateDevice");
            break;
        }
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "queue");
        check(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&allocator)), "allocator");
        check(device->CreateCommandList(0, q.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "list");
        check(list->Close(), "close initial list");
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(event != nullptr, "CreateEvent");
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap.NumDescriptors = 1;
        check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtv)), "descriptor heap");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        // Start windowed. No ALLOW_MODE_SWITCH, ResizeTarget or display-mode writes.
        ComPtr<IDXGISwapChain1> swap;
        check(factory->CreateSwapChainForHwnd(queue.Get(), window, &desc, nullptr, nullptr, &swap),
              "CreateSwapChainForHwnd");
        check(swap.As(&chain), "IDXGISwapChain3");
        check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "MakeWindowAssociation");
        LT12Effect* created = nullptr;
        check(LT12Create(device.Get(), &created), "LT12Create");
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
        check(drain(), "drain before resize");
        LT12Reset(effect.get());
        staging.Reset();
        check(chain->ResizeBuffers(0, x, y, DXGI_FORMAT_UNKNOWN, 0), "ResizeBuffers");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        check(chain->GetDesc1(&desc), "GetDesc1");
        w = desc.Width;
        h = desc.Height;
        require(w && h && (!x || w == x) && (!y || h == y), "unexpected back-buffer size");
        std::printf("resized width=%u height=%u\n", w, h);

        // Two non-overlapping readbacks. Row pitches are multiples of 256,
        // starting offsets are multiples of 512, even for an odd-sized window.
        rows = std::min(h, 16u);
        pitch = (w * 4 + 511u) & ~511u;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = UINT64(pitch) * rows * 2;
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging)), "staging buffer");
        lastActive = -1;
    }

    void transition(bool enter) {
        check(drain(), "drain before transition");
        LT12Reset(effect.get());
        if (enter) attempted = true;
        const auto hr = chain->SetFullscreenState(enter ? TRUE : FALSE, nullptr);
        std::printf("SetFullscreenState request=%d hr=%08lX\n", enter, hr);
        check(hr, "SetFullscreenState");
        verify(enter);
        resize(0, 0); // Required for a flip-model transition before Present.
        verify(enter);
        std::printf("GetFullscreenState verified=%d\n", enter);
        if (!enter) attempted = false;
    }

    void barrier(ID3D12Resource* back, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {back, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &b);
    }

    void draw(ID3D12Resource* back) {
        barrier(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto target = rtv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(back, nullptr, target);
        for (UINT i = 0; i < 8; ++i) {
            const float color[] = {(i & 2) ? .02f : .94f, (i & 4) ? .02f : .94f, (i & 1) ? .02f : .94f, 1};
            const D3D12_RECT rect{LONG(i * w / 8), 0, LONG((i+1) * w / 8), LONG(h)};
            if (rect.left != rect.right) list->ClearRenderTargetView(target, color, 1, &rect);
        }
        barrier(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    }

    void sample(ID3D12Resource* back, UINT plane) {
        barrier(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = back;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        dst.pResource = staging.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = {UINT64(plane)*pitch*rows, {format,w,rows,1,pitch}};
        const UINT top = (h-rows)/2;
        const D3D12_BOX box{0,top,0,w,top+rows,1};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        barrier(back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    }

    using Samples = std::vector<unsigned char>;
    Samples compare(bool enabled) {
        Samples result(size_t(w)*4*rows);
        const D3D12_RANGE read{0, SIZE_T(pitch)*rows*2}, empty{};
        void* data = nullptr;
        check(staging->Map(0, &read, &data), "readback");
        unsigned changed = 0, low = 255, high = 0;
        bool opaque = true;
        for (UINT row = 0; row < rows; ++row) {
            const auto raw = static_cast<const unsigned char*>(data) + row*pitch;
            const auto output = raw + pitch*rows;
            for (UINT i = 0; i < w*4; ++i) {
                result[row*w*4+i] = output[i];
                if (i%4 == 3) opaque &= raw[i] == 255 && output[i] == 255;
                else {
                    if (raw[i] != output[i]) ++changed;
                    low = std::min<unsigned>(low, output[i]);
                    high = std::max<unsigned>(high, output[i]);
                }
            }
        }
        staging->Unmap(0, &empty);
        std::printf("pixels enabled=%d channels_changed=%u range=%u..%u\n", enabled, changed, low, high);
        require(opaque, "alpha changed");
        require(high - low > 50, "flat or black frame");
        require(enabled ? changed > result.size()/100 : changed == 0, "effect or bypass mismatch");
        return result;
    }

    Samples frame(const Options& opt, const LT11Settings& settings, bool reject = false) {
        check(allocator->Reset(), "allocator reset");
        check(list->Reset(allocator.Get(), nullptr), "command list reset");
        ComPtr<ID3D12Resource> back;
        check(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)), "GetBuffer");
        draw(back.Get());
        sample(back.Get(), 0);
        verify(opt.exclusive);
        const auto rendered = opt.controlled ?
            LT12RenderAuto(effect.get(), chain.Get(), list.Get(), settings.seconds,
                         opt.fallback && !replaced ? LT11_SCRGB : LT11_SDR) :
            LT12Render(effect.get(), chain.Get(), list.Get(), &settings);
        const bool active = rendered == S_OK;
        const bool probe = opt.smoke || int(active) != lastActive;
        if (probe) sample(back.Get(), 1);
        check(list->Close(), "close");
        ID3D12CommandList* cmds[] = {list.Get()};
        queue->ExecuteCommandLists(1, cmds);
        const auto presented = chain->Present(1, 0);
        if (opt.controlled) LT12Presented(effect.get(), chain.Get(), presented);
        check(drain(), "frame completion");
        check(presented, "Present");
        verify(opt.exclusive);
        if (reject) require(rendered == E_INVALIDARG, "invalid config accepted");
        else if (opt.fallback && !replaced && rendered == DXGI_ERROR_UNSUPPORTED) {
            if (!refusalTime) refusalTime = GetTickCount64();
            ++refused;
        }
        else if (!(opt.controlled && rendered == S_FALSE)) check(rendered, "LT12Render");
        lastActive = int(active);
        active ? ++processed : ++bypassed;
        if (!probe) return {};
        std::printf("presented dxgi_fullscreen=%d controlled=%d preset=%d hr=%08lX\n",
                    opt.exclusive, opt.controlled, opt.controlled ? -1 : int(settings.preset), rendered);
        return compare(active);
    }

    void smoke(const Options& opt) {
        resize(width, height);
        std::vector<Samples> results;
        frame(opt, {LT11_VHS_TAPE, -0.5f}, true);
        for (auto preset : presets) {
            if (!pump()) throw Failure{"cancelled", E_ABORT, 1};
            const auto pixels = frame(opt, {preset});
            require(std::find(results.begin(), results.end(), pixels) == results.end(),
                    "two presets produced identical pixels");
            results.push_back(pixels);
        }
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
                if (IsIconic(window) || rect.right < 16 || rect.bottom < 16) {
                    Sleep(15);
                    continue;
                }
                if (w != UINT(rect.right) || h != UINT(rect.bottom))
                    resize(UINT(rect.right), UINT(rect.bottom));
                if (opt.fallback && !replaced && refusalTime && GetTickCount64()-refusalTime>=2800) {
                    require(refused < 30, "repeated unsupported commands");
                    std::printf("windowed fallback refusals=%u reset=1\n", refused);
                    resize(w,h);
                    replaced = true;
                }
                frame(opt, {LT11_VHS_TAPE, float(GetTickCount64() - start) * 0.001f});
            }
            if (opt.exclusive) transition(false);
        }
        verify(false);
        std::printf("summary processed=%u bypassed=%u dxgi_windowed=1\n", processed, bypassed);
        if (opt.fallback) require(replaced && refused>0, "missing windowed rejection");
        require(processed != 0, "no enabled frame was presented");
    }

    // Also called if the test failed in the middle of a transition.
    bool restore() noexcept {
        if (!attempted) return true;
        drain();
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
        std::puts("Usage: lumatape_d3d12_testcard [--smoke | [--controlled] [--exclusive | --fallback]] [--untitled] [--seconds 1..60]");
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
