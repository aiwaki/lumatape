// Unmodified game analogue. Every API presents the same moving SDR scene.
// The optional probes observe known patches of our own foreground window.
#include <windows.h>
#include <d3d9.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <gl/GL.h>
#include <wrl/client.h>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {
using Microsoft::WRL::ComPtr;
constexpr int unavailable = 77;
struct Options {
    std::string_view api;
    unsigned seconds = 12;
    bool borderless = false, fullscreen = false, probe = false, wide = false;
};

bool parse(int argc, char** argv, Options& options) {
    // The launcher starts dedicated test copies with no arguments. Only the
    // actual module name selects a default, never a caller-provided argv[0].
    if (argc == 1) {
        wchar_t path[32768];
        const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        if (!length || length >= ARRAYSIZE(path)) return false;
        const std::wstring_view full(path, length);
        const auto name = full.substr(full.find_last_of(L"\\/") + 1);
        if (name == L"lumatape_api_d3d9.exe") options.api = "d3d9";
        else if (name == L"lumatape_api_d3d11.exe") options.api = "d3d11";
        else if (name == L"lumatape_api_d3d9_fullscreen.exe") {
            options.api = "d3d9";
            options.fullscreen = true;
        } else if (name == L"lumatape_api_d3d11_fullscreen.exe") {
            options.api = "d3d11";
            options.fullscreen = true;
        }
        else return false;
        // Reading the desktop can disturb true exclusive presentation.
        options.probe = !options.fullscreen;
    }
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--borderless") options.borderless = true;
        else if (arg == "--fullscreen") options.fullscreen = true;
        else if (arg == "--wide") options.wide = true;
        else if (arg == "--probe") options.probe = true;
        else if (arg == "--api" && i+1 < argc) options.api = argv[++i];
        else if (arg == "--seconds" && i+1 < argc) {
            const std::string_view value(argv[++i]);
            auto result = std::from_chars(value.data(), value.data()+value.size(), options.seconds);
            if (result.ec != std::errc{} || result.ptr != value.data()+value.size() ||
                options.seconds < 1 || options.seconds > 120) return false;
        } else return false;
    }
    if (options.fullscreen && (options.borderless || options.api == "opengl")) return false;
    if (options.wide && (options.borderless || options.fullscreen)) return false;
    return options.api == "d3d9" || options.api == "d3d11" ||
           options.api == "d3d12" || options.api == "opengl";
}

struct Failure {
    const char* stage;
    HRESULT result;
    int code;
};
void require(bool ok, const char* stage, int code = 1) {
    if (!ok) throw Failure{stage, E_FAIL, code};
}
void check(HRESULT hr, const char* stage) {
    if (hr != S_OK) {
        bool skip = hr == D3DERR_NOTAVAILABLE || hr == DXGI_ERROR_UNSUPPORTED ||
                    hr == DXGI_STATUS_OCCLUDED || hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
        throw Failure{stage, hr, skip ? unavailable : 1};
    }
}

LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_CLOSE || (msg == WM_KEYDOWN && w == VK_ESCAPE)) {
        PostQuitMessage(0);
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

// A 960x540 fixture has 120-pixel pillars when fitted to 4:3. With a
// centred crop its top bars end at y=90 instead of y=135. No dependency
// on the renderer or controller: identify each layout from displayed RGB.
void probeGeometry(HWND window) {
    RECT r{};
    if (GetForegroundWindow()!=window || !IsWindowVisible(window) || IsIconic(window) ||
        !GetClientRect(window, &r) || r.right!=960 || r.bottom!=540) return;
    // Avoid the ReShade welcome banner across the top of the window.
    POINT points[] = {{2,270},{60,270},{119,270},{130,270},{3,3},{420,113}};
    COLORREF samples[ARRAYSIZE(points)]{};
    for (auto& p : points)
        if (!ClientToScreen(window, &p) || WindowFromPoint(p)!=window) return;
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    auto dc = GetDC(nullptr);
    if (!dc) return;
    bool ok = true;
    for (size_t i=0; i<ARRAYSIZE(points); ++i) {
        const auto p = points[i];
        if (GetForegroundWindow()!=window || WindowFromPoint(p)!=window ||
            (samples[i]=GetPixel(dc,p.x,p.y))==CLR_INVALID) {
            ok = false;
            break;
        }
    }
    ReleaseDC(nullptr, dc);
    if (!ok || GetForegroundWindow()!=window) return;
    for (const auto& p : points) if (WindowFromPoint(p)!=window) return;
    const auto black = [](COLORREF c) {
        return GetRValue(c)<24 && GetGValue(c)<24 && GetBValue(c)<24;
    };
    const auto cyan = [](COLORREF c) {
        return GetRValue(c)<110 && GetGValue(c)>115 && GetBValue(c)>115;
    };
    const auto green = [](COLORREF c) {
        return GetRValue(c)<90 && GetGValue(c)>140 && GetBValue(c)<90;
    };
    const auto& [edge, side, inner, body, corner, boundary] = samples;
    const bool white = GetRValue(corner)>150 && GetGValue(corner)>150 && GetBValue(corner)>150;
    const char* observed = "unknown";
    if (cyan(body)) {
        if (black(edge) && black(side) && black(inner) && green(boundary)) observed = "fit43";
        else if (cyan(side) && cyan(inner)) {
            if (black(edge) && black(corner) && green(boundary)) observed = "convex";
            else if (cyan(edge) && cyan(boundary)) observed = "crop43";
            else if (cyan(edge) && green(boundary)) {
                if (black(corner)) observed = "rounded";
                else if (white) observed = "flat";
            }
        }
    }
    std::printf("geometry qpc=%lld observed=%s bgr=%06lx,%06lx,%06lx,%06lx,%06lx,%06lx\n",
                tick.QuadPart, observed, edge, side, inner, body, corner, boundary);
}

// Observe only the central color patches of our own foreground window, once
// per second on request. The window DC can return the previous GDI backing
// store after a flip or resize. Read the displayed patch only after checking
// all four corners are still on the fixture. No bitmap is saved.
bool probe(HWND window, unsigned elapsed) {
    constexpr int width = 160, height = 16;
    RECT r{};
    if (GetForegroundWindow() != window || !IsWindowVisible(window) || IsIconic(window) ||
        !GetClientRect(window,&r) || r.right < 320 || r.bottom < 96) {
        std::printf("probe ms=%u status=skipped\n",elapsed);
        return false;
    }
    POINT pos{(r.right-width)/2,(r.bottom-height)/2};
    if (!ClientToScreen(window,&pos)) return false;
    for (int dy : {0,height-1}) for (int dx : {0,width-1}) {
        if (WindowFromPoint({pos.x+dx,pos.y+dy}) != window) {
            std::printf("probe ms=%u status=obscured\n",elapsed);
            return false;
        }
    }
    const auto dc = GetDC(nullptr);
    if (!dc) return false;
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = width;
    h.biHeight = -height;
    h.biPlanes = 1;
    h.biBitCount = 32;
    h.biCompression = BI_RGB;
    const auto memory = CreateCompatibleDC(dc);
    void* bits = nullptr;
    const auto bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    const auto old = memory && bitmap ? SelectObject(memory,bitmap) : nullptr;
    bool read = old && BitBlt(memory,0,0,width,height,dc,pos.x,pos.y,SRCCOPY) &&
                GdiFlush() && GetForegroundWindow()==window;
    unsigned rgb[2][3]{}, delta = 0;
    if (read) {
        const auto* pixels = static_cast<const RGBQUAD*>(bits);
        for (int y=0;y<height;++y) for (int side=0;side<2;++side) {
            // Leave a 32 px guard on each side of the color transition.
            for (int x=0;x<48;++x) {
                const auto* p = pixels + y*width + side*(width-48) + x;
                rgb[side][0] += p->rgbRed;
                rgb[side][1] += p->rgbGreen;
                rgb[side][2] += p->rgbBlue;
                if (x != 0) delta += std::abs(int(p->rgbRed)-p[-1].rgbRed) +
                    std::abs(int(p->rgbGreen)-p[-1].rgbGreen) + std::abs(int(p->rgbBlue)-p[-1].rgbBlue);
            }
        }
        for (auto& side:rgb) for (unsigned& channel:side) channel /= height*48;
    }
    if (old) SelectObject(memory,old);
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    ReleaseDC(nullptr,dc);
    const auto& a = rgb[0];
    const auto& b = rgb[1];
    // Distinguish an unavailable readback (including a black DWM surface)
    // from a genuinely clean unfiltered image with zero spatial differences.
    const bool valid = read && a[1] > a[0]+45 && a[2] > a[0]+45 && b[0] > b[1]+35 && b[1] > b[2]+20;
    std::printf("probe ms=%u status=%s grain=%.3f left=%u,%u,%u right=%u,%u,%u\n",elapsed,
                valid?"valid":"invalid",delta/(height*47*2*3.0),a[0],a[1],a[2],b[0],b[1],b[2]);
    return valid;
}

std::array<float, 4> color(unsigned rgb) {
    return {float(rgb >> 16)/255.f, float((rgb >> 8)&255)/255.f, float(rgb&255)/255.f, 1.f};
}

struct DX9 {
    ComPtr<IDirect3D9> factory;
    ComPtr<IDirect3DDevice9> device;
    HWND window = nullptr;

    void verify(bool fullscreen) {
        ComPtr<IDirect3DSwapChain9> chain;
        check(device->GetSwapChain(0, &chain), "D3D9 GetSwapChain");
        D3DPRESENT_PARAMETERS actual{};
        check(chain->GetPresentParameters(&actual), "D3D9 GetPresentParameters");
        require((actual.Windowed == FALSE) == fullscreen, "D3D9 presentation mode",
                fullscreen ? unavailable : 1);
    }
    D3DPRESENT_PARAMETERS parameters() const {
        D3DPRESENT_PARAMETERS pp{};
        pp.hDeviceWindow = window;
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
        return pp;
    }
    void open(HWND hwnd, bool fullscreen) {
        window = hwnd;
        factory.Attach(Direct3DCreate9(D3D_SDK_VERSION));
        require(factory != nullptr, "Direct3DCreate9", unavailable);
        auto pp = parameters();
        if (fullscreen) {
            require(factory->GetAdapterMonitor(D3DADAPTER_DEFAULT) ==
                    MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL), "D3D9 adapter monitor", unavailable);
            D3DDISPLAYMODE mode{};
            check(factory->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode), "D3D9 GetAdapterDisplayMode");
            pp.Windowed = FALSE;
            pp.BackBufferWidth = mode.Width;
            pp.BackBufferHeight = mode.Height;
            pp.BackBufferFormat = mode.Format;
            pp.FullScreen_RefreshRateInHz = mode.RefreshRate;
        }
        check(factory->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
              D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device), "D3D9 CreateDevice");
        if (fullscreen) {
            verify(true);
            std::puts("d3d9_windowed=0");
        }
    }
    void restore() {
        if (!device) return;
        auto pp = parameters();
        check(device->Reset(&pp), "D3D9 reset to windowed");
        verify(false);
        std::puts("d3d9_windowed=1");
    }
    void begin() { check(device->BeginScene(), "BeginScene"); }
    void fill(RECT r, unsigned rgb) {
        D3DRECT rect{r.left, r.top, r.right, r.bottom};
        check(device->Clear(1, &rect, D3DCLEAR_TARGET, rgb|0xff000000, 1.f, 0), "D3D9 Clear");
    }
    void present() {
        check(device->EndScene(), "EndScene");
        check(device->Present(nullptr, nullptr, nullptr, nullptr), "D3D9 Present");
    }
};

struct Flip {
    ComPtr<IDXGISwapChain3> swap;
    bool attempted = false;
    ~Flip() {
        // Last resort if an earlier error interrupted the checked restore.
        if (attempted) swap->SetFullscreenState(FALSE, nullptr);
    }
    void verify(bool expected) {
        BOOL fullscreen = FALSE;
        check(swap->GetFullscreenState(&fullscreen, nullptr), "GetFullscreenState");
        require((fullscreen != FALSE) == expected, "DXGI presentation mode", expected ? unavailable : 1);
    }
    void setMode(bool enter) {
        if (enter) attempted = true;
        const auto result = swap->SetFullscreenState(enter ? TRUE : FALSE, nullptr);
        std::printf("SetFullscreenState request=%d hr=%08lX\n", enter, result);
        check(result, "SetFullscreenState");
        verify(enter);
        // No ALLOW_MODE_SWITCH or ResizeTarget. Keep the desktop mode.
        check(swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0), "ResizeBuffers");
        verify(enter);
        // This is the DXGI state only. It cannot establish display ownership.
        std::printf("dxgi_fullscreen=%d\n", enter);
        if (!enter) attempted = false;
    }
    void createSwap(HWND hwnd, IUnknown* source, bool fullscreen) {
        ComPtr<IDXGIFactory2> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.BufferCount = 2;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.SampleDesc.Count = 1;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> chain;
        check(factory->CreateSwapChainForHwnd(source, hwnd, &desc, nullptr, nullptr, &chain), "CreateSwapChain");
        check(factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER), "MakeWindowAssociation");
        check(chain.As(&swap), "IDXGISwapChain3");
        if (fullscreen) setMode(true);
    }
};

struct DX11 : Flip {
    ComPtr<ID3D11DeviceContext1> context;
    ComPtr<ID3D11RenderTargetView> target;
    void open(HWND hwnd, bool fullscreen) {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> immediate;
        check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
              D3D11_SDK_VERSION, &device, nullptr, &immediate), "D3D11CreateDevice");
        check(immediate.As(&context), "ID3D11DeviceContext1");
        D3D11_FEATURE_DATA_D3D11_OPTIONS features{};
        check(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &features, sizeof(features)), "features");
        require(features.ClearView != FALSE, "D3D11 ClearView", unavailable);
        createSwap(hwnd, device.Get(), fullscreen);
        ComPtr<ID3D11Texture2D> buffer;
        check(swap->GetBuffer(0, IID_PPV_ARGS(&buffer)), "D3D11 GetBuffer");
        check(device->CreateRenderTargetView(buffer.Get(), nullptr, &target), "D3D11 RTV");
    }
    void restore() {
        if (!attempted) return;
        context->ClearState();
        target.Reset();
        context->Flush();
        setMode(false);
    }
    void begin() {}
    void fill(RECT r, unsigned rgb) { context->ClearView(target.Get(), color(rgb).data(), &r, 1); }
    void present() { check(swap->Present(1, 0), "D3D11 Present"); }
};

struct DX12 : Flip {
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12Resource> buffers[2];
    D3D12_CPU_DESCRIPTOR_HANDLE targets[2]{};
    ComPtr<ID3D12Fence> fence;
    UINT64 serial = 0;
    UINT frame = 0;
    HANDLE event = nullptr;
    ~DX12() { if (event) CloseHandle(event); }

    void open(HWND hwnd, bool fullscreen) {
        ComPtr<ID3D12Device> device;
        check(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "D3D12CreateDevice");
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "queue");
        createSwap(hwnd, queue.Get(), fullscreen);
        D3D12_DESCRIPTOR_HEAP_DESC views{};
        views.NumDescriptors = 2;
        views.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        check(device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&heap)), "RTV heap");
        for (UINT i = 0; i < 2; ++i) {
            check(swap->GetBuffer(i, IID_PPV_ARGS(&buffers[i])), "D3D12 GetBuffer");
            targets[i] = heap->GetCPUDescriptorHandleForHeapStart();
            targets[i].ptr += i * device->GetDescriptorHandleIncrementSize(views.Type);
            device->CreateRenderTargetView(buffers[i].Get(), nullptr, targets[i]);
        }
        check(device->CreateCommandAllocator(desc.Type, IID_PPV_ARGS(&allocator)), "allocator");
        check(device->CreateCommandList(0, desc.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "list");
        check(list->Close(), "initial close");
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(event != nullptr, "CreateEvent");
    }
    void restore() {
        if (!attempted) return;
        // present() waits on the fence before returning.
        list.Reset();
        for (auto& buffer : buffers) buffer.Reset();
        setMode(false);
    }
    void transition(D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {buffers[frame].Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &barrier);
    }
    void begin() {
        frame = swap->GetCurrentBackBufferIndex();
        check(allocator->Reset(), "allocator reset");
        check(list->Reset(allocator.Get(), nullptr), "list reset");
        transition(D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    void fill(RECT r, unsigned rgb) {
        list->ClearRenderTargetView(targets[frame], color(rgb).data(), 1, &r);
    }
    void present() {
        transition(D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        check(list->Close(), "close");
        ID3D12CommandList* batch[] = {list.Get()};
        queue->ExecuteCommandLists(1, batch);
        const auto hr = swap->Present(1, 0);
        // Keep one frame in flight. Drain even after a failed Present before
        // releasing the back buffers or reusing the command allocator.
        check(queue->Signal(fence.Get(), ++serial), "signal");
        check(fence->SetEventOnCompletion(serial, event), "fence event");
        require(WaitForSingleObject(event, 5000) == WAIT_OBJECT_0, "queue timeout");
        require(fence->GetCompletedValue() == serial, "GPU removed");
        check(hr, "D3D12 Present");
    }
};

struct GL {
    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC rc = nullptr;
    using Generate = void (APIENTRY *)(GLsizei, GLuint*);
    using Bind = void (APIENTRY *)(GLenum, GLuint);
    using Delete = void (APIENTRY *)(GLsizei, const GLuint*);
    Bind bind = nullptr;
    Delete release = nullptr;
    GLuint offscreen = 0;
    int height = 0;
    ~GL() {
        if (rc) {
            if (offscreen && release && wglGetCurrentContext()==rc) release(1,&offscreen);
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(rc);
        }
        if (dc) ReleaseDC(window, dc);
    }
    void open(HWND hwnd, bool /*fullscreen*/) {
        window = hwnd;
        dc = GetDC(window);
        require(dc != nullptr, "GetDC");
        PIXELFORMATDESCRIPTOR desc{};
        desc.nSize = sizeof(desc);
        desc.nVersion = 1;
        desc.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        desc.iPixelType = PFD_TYPE_RGBA;
        desc.cColorBits = 24;
        int format = ChoosePixelFormat(dc, &desc);
        require(format && SetPixelFormat(dc, format, &desc), "pixel format", unavailable);
        rc = wglCreateContext(dc);
        require(rc && wglMakeCurrent(dc, rc), "OpenGL context", unavailable);
        std::printf("renderer=%s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
        RECT r{};
        require(GetClientRect(window, &r) != 0, "client");
        height = r.bottom;
        glDisable(GL_DITHER);
        glEnable(GL_SCISSOR_TEST);
        // Simulate a game that leaves a non-default draw FBO bound at swap.
        // No draws target this object. Old GL 1.1 drivers can still run the scene.
        auto proc = [](const char *name) -> PROC {
            auto p = wglGetProcAddress(name);
            return uintptr_t(p)>3 && uintptr_t(p)!=UINTPTR_MAX ? p : nullptr;
        };
        auto gen = reinterpret_cast<Generate>(proc("glGenFramebuffers"));
        bind = reinterpret_cast<Bind>(proc("glBindFramebuffer"));
        release = reinterpret_cast<Delete>(proc("glDeleteFramebuffers"));
        if (gen && bind && release) gen(1,&offscreen);
    }
    void verify(bool) {}
    void restore() {}
    void begin() {}
    void fill(RECT r, unsigned rgb) {
        auto c = color(rgb);
        glScissor(r.left, height-r.bottom, r.right-r.left, r.bottom-r.top);
        glClearColor(c[0], c[1], c[2], c[3]);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    void present() {
        constexpr GLenum drawFbo=0x8CA9, binding=0x8CA6;
        if (offscreen) bind(drawFbo,offscreen);
        require(glGetError() == GL_NO_ERROR && SwapBuffers(dc), "GL swap");
        if (offscreen) {
            GLint after=0;
            glGetIntegerv(binding,&after);
            require(GLuint(after)==offscreen && glGetError()==GL_NO_ERROR, "GL state after swap");
            bind(drawFbo,0);
        }
        Sleep(1);
    }
};

template<class Renderer>
void draw(Renderer& renderer, HWND window, const Options& opt) {
    RECT client{};
    require(GetClientRect(window, &client) != 0, "client");
    const int w = client.right, h = client.bottom;
    require(w >= 320 && h >= 96, "window too small");
    unsigned nextProbe = 250, nextGeometry = 250, probes = 0, presented = 0;
    if (opt.wide) require(w == 960 && h == 540, "wide scene size", unavailable);
    const auto start = GetTickCount64();
    while (pump()) {
        auto elapsed = unsigned(GetTickCount64()-start);
        if (elapsed >= opt.seconds*1000) break;
        renderer.begin();
        renderer.fill({0, 0, w/2, h}, 0x20cfc4);
        renderer.fill({w/2, 0, w, h}, 0xee7828);
        constexpr unsigned bars[] = {0xffffff,0xffff00,0x00ffff,0x00ff00,0xff00ff,0xff0000,0x0000ff,0x000000};
        for (int i=0; i<8; ++i) renderer.fill({w*i/8, 0, w*(i+1)/8, h/4}, bars[i]);
        int x = int(elapsed%3000)*(w-32)/3000;
        renderer.fill({0, h*3/4, w, h}, 0x121722);
        renderer.fill({x, h*3/4, x+32, h}, 0xffffff);
        renderer.present();
        if (opt.fullscreen) renderer.verify(true);
        if (++presented == 1) std::printf("presented=1 ms=%u generation=1 foreground=%d\n",
                                         elapsed, GetForegroundWindow()==window);
        if (opt.probe && elapsed >= nextProbe) {
            if (probe(window, elapsed)) ++probes;
            nextProbe = elapsed+1000;
        }
        if (opt.wide && opt.probe && elapsed >= nextGeometry) {
            probeGeometry(window);
            nextGeometry = elapsed+200;
        }
    }
    std::printf("summary presented=%u generations=1 valid_probes=%u\n", presented, probes);
    require(presented > 0, "no presentation");
    require(!opt.probe || probes > 0, "visible color probes unavailable", unavailable);
}

template<class Renderer>
void run(HWND window, const Options& opt) {
    Renderer renderer;
    if (opt.fullscreen) {
        ShowWindow(window, SW_SHOW);
        UpdateWindow(window);
        require(pump() && GetForegroundWindow() == window, "fullscreen needs focus", unavailable);
    }
    try {
        renderer.open(window, opt.fullscreen);
        if (!opt.fullscreen) {
            ShowWindow(window, SW_SHOW);
            UpdateWindow(window);
        }
        draw(renderer, window, opt);
    } catch (const Failure&) {
        if (opt.fullscreen) renderer.restore();
        throw;
    }
    if (opt.fullscreen) renderer.restore();
}

bool localConsole() {
    DWORD session = 0;
    return !GetSystemMetrics(SM_REMOTESESSION) &&
           ProcessIdToSessionId(GetCurrentProcessId(), &session) &&
           session == WTSGetActiveConsoleSessionId();
}
} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Options options;
    if (!parse(argc, argv, options)) {
        std::fprintf(stderr, "Usage: %s --api d3d9|d3d11|d3d12|opengl [--seconds 1..120] "
                     "[--wide | --borderless | --fullscreen (Direct3D only)] [--probe]\n", argv[0]);
        return 2;
    }
    if (options.fullscreen && !localConsole()) {
        std::puts("UNAVAILABLE --fullscreen requires a local console. Remote sessions cannot verify display ownership.");
        return unavailable;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND window = nullptr;
    try {
        WNDCLASSW cls{};
        cls.lpfnWndProc = procedure;
        cls.style = CS_OWNDC;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"GraphicsSceneWindow";
        require(RegisterClassW(&cls) != 0, "class");
        MONITORINFO m{};
        m.cbSize = sizeof(m);
        require(GetMonitorInfoW(MonitorFromPoint({0,0}, MONITOR_DEFAULTTOPRIMARY), &m), "monitor");
        const bool coverMonitor = options.borderless || options.fullscreen;
        DWORD style = coverMonitor ? WS_POPUP : WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT rect{0,0,960,options.wide ? 540 : 720};
        if (coverMonitor) rect = m.rcMonitor;
        else if (options.wide)
            require(AdjustWindowRectExForDpi(&rect, style, FALSE, 0, GetDpiForSystem()), "wide window size");
        else require(AdjustWindowRect(&rect, style, FALSE), "window size");
        int width = rect.right-rect.left, height = rect.bottom-rect.top;
        int x = coverMonitor ? rect.left : m.rcWork.left+(m.rcWork.right-m.rcWork.left-width)/2;
        int y = coverMonitor ? rect.top : m.rcWork.top+(m.rcWork.bottom-m.rcWork.top-height)/2;
        window = CreateWindowW(cls.lpszClassName, L"Graphics test card", style,
            x, y, width, height, nullptr, nullptr, cls.hInstance, nullptr);
        require(window != nullptr, "window");
        std::printf("api=%s mode=%s\n", options.api.data(),
                    options.fullscreen?"fullscreen":options.borderless?"borderless":"windowed");
        if (options.api == "d3d9") run<DX9>(window, options);
        else if (options.api == "d3d11") run<DX11>(window, options);
        else if (options.api == "d3d12") run<DX12>(window, options);
        else run<GL>(window, options);
    } catch (const Failure& error) {
        if (window) DestroyWindow(window);
        std::fprintf(stderr, "%s stage=%s result=0x%08lx\n", error.code==unavailable?"UNAVAILABLE":"FAIL",
                     error.stage, (unsigned long)error.result);
        return error.code;
    }
    DestroyWindow(window);
    std::puts("PASS presentation");
    return 0;
}
