#include "capture.h"

#include <windows.h>
#include <roapi.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <dwmapi.h>
#include <GL/gl.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

#include "display_color.h"
#include "capture_lifecycle.h"
#include "capture_stop.h"
#include "hdr_swapchain.h"

using winrt::com_ptr;
using namespace winrt::Windows::Graphics;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using winrt::Windows::Foundation::Metadata::ApiInformation;

namespace {
constexpr GLenum kReadOnly = 0x0000; // WGL_ACCESS_READ_ONLY_NV
constexpr GLenum kClampToEdge = 0x812F;
constexpr GLenum kRGBA16F = 0x881A, kHalfFloat = 0x140B;
constexpr GLenum kRGBA8 = 0x8058, kBGRA = 0x80E1;
constexpr GLenum kPixelUnpackBuffer = 0x88EC, kPixelUnpackBufferBinding = 0x88EF;
constexpr int kBuffers = 2;

constexpr int32_t interval_us(int64_t ticks_100ns) {
    return ticks_100ns < 0 || ticks_100ns / 10 > INT32_MAX ? -1 : static_cast<int32_t>(ticks_100ns / 10);
}
static_assert(interval_us(0) == 0 && interval_us(10000) == 1000 && interval_us(166667) == 16666 &&
    interval_us(-1) == -1 && interval_us(INT64_MAX) == -1);

// Keep capture cadence independent of display pacing. WGC can skip an
// otherwise eligible compositor frame at the system's default interval.
// The setting and readback are optional, even on a recent Windows build.
int32_t configure_capture_interval(const GraphicsCaptureSession& session) noexcept {
    try {
        if (!ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession", L"MinUpdateInterval"))
            return -1;
        wchar_t value[7]{};
        const auto length = GetEnvironmentVariableW(L"LUMATAPE_WGC_INTERVAL", value, 7);
        const bool system = length == 6 && std::wstring_view(value, length) == L"system";
        if (!system) {
            try { session.MinUpdateInterval(std::chrono::milliseconds(1)); }
            catch (...) { return -2; }
        }
        return interval_us(session.MinUpdateInterval().count());
    } catch (...) {
        return -1;
    }
}

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void check_win32(BOOL ok, const char* what) {
    if (!ok) throw std::runtime_error(std::string(what) + " (Win32 " + std::to_string(GetLastError()) + ")");
}

void write_error(char* out, uint32_t capacity, std::string_view message) noexcept {
    if (!out || !capacity) return;
    const size_t count = std::min<size_t>(message.size(), capacity - 1);
    memcpy(out, message.data(), count);
    out[count] = '\0';
}

template <typename F>
int32_t boundary(char* error, uint32_t capacity, F&& action) noexcept {
    if (error && capacity) error[0] = '\0';
    try { return action(); }
    catch (const winrt::hresult_error& e) {
        try { write_error(error, capacity, winrt::to_string(e.message()) + " (HRESULT " + std::to_string(static_cast<int32_t>(e.code())) + ")"); }
        catch (...) { write_error(error, capacity, "Windows capture operation failed"); }
    }
    catch (const std::exception& e) { write_error(error, capacity, e.what()); }
    catch (...) { write_error(error, capacity, "Unknown Windows capture failure"); }
    return -1;
}

int64_t qpc_100ns() {
    LARGE_INTEGER counter{}, frequency{};
    check_win32(QueryPerformanceFrequency(&frequency), "QueryPerformanceFrequency");
    check_win32(QueryPerformanceCounter(&counter), "QueryPerformanceCounter");
    // Divide first: uptime * 10,000,000 can otherwise overflow int64.
    return (counter.QuadPart / frequency.QuadPart) * 10000000LL +
        (counter.QuadPart % frequency.QuadPart) * 10000000LL / frequency.QuadPart;
}

VhsCaptureTelemetryV1 fresh_telemetry() {
    VhsCaptureTelemetryV1 result{};
    result.struct_size = sizeof(result);
    result.version = 1;
    result.incoming_age_100ns = result.source_idle_100ns = -1;
    return result;
}

template <typename T>
T gl_proc(const char* name) {
    const auto p = wglGetProcAddress(name);
    if (!p || p == reinterpret_cast<PROC>(1) || p == reinterpret_cast<PROC>(2) ||
        p == reinterpret_cast<PROC>(3) || p == reinterpret_cast<PROC>(-1)) return nullptr;
    return reinterpret_cast<T>(p);
}

bool has_extension(std::string_view list, std::string_view required) {
    size_t begin = 0;
    while (begin < list.size()) {
        const size_t end = list.find(' ', begin);
        if (list.substr(begin, end == list.npos ? list.size() - begin : end - begin) == required) return true;
        if (end == list.npos) break;
        begin = end + 1;
    }
    return false;
}

struct Interop {
    HANDLE (WINAPI* open)(void*) = nullptr;
    BOOL (WINAPI* close)(HANDLE) = nullptr;
    HANDLE (WINAPI* register_object)(HANDLE, void*, GLuint, GLenum, GLenum) = nullptr;
    BOOL (WINAPI* unregister_object)(HANDLE, HANDLE) = nullptr;
    BOOL (WINAPI* lock)(HANDLE, GLint, HANDLE*) = nullptr;
    BOOL (WINAPI* unlock)(HANDLE, GLint, HANDLE*) = nullptr;

    void load() {
        using GetExtensionsARB = const char* (WINAPI*)(HDC);
        using GetExtensionsEXT = const char* (WINAPI*)();
        const auto arb = gl_proc<GetExtensionsARB>("wglGetExtensionsStringARB");
        const auto ext = gl_proc<GetExtensionsEXT>("wglGetExtensionsStringEXT");
        const char* extensions = arb ? arb(wglGetCurrentDC()) : (ext ? ext() : nullptr);
        require(extensions && has_extension(extensions, "WGL_NV_DX_interop") &&
            has_extension(extensions, "WGL_NV_DX_interop2"),
            "Full mode unavailable: this OpenGL driver lacks WGL_NV_DX_interop2; use Lightweight");
        open = gl_proc<decltype(open)>("wglDXOpenDeviceNV");
        close = gl_proc<decltype(close)>("wglDXCloseDeviceNV");
        register_object = gl_proc<decltype(register_object)>("wglDXRegisterObjectNV");
        unregister_object = gl_proc<decltype(unregister_object)>("wglDXUnregisterObjectNV");
        lock = gl_proc<decltype(lock)>("wglDXLockObjectsNV");
        unlock = gl_proc<decltype(unlock)>("wglDXUnlockObjectsNV");
        require(open && close && register_object && unregister_object && lock && unlock,
            "The driver advertises WGL interop but required entry points are missing");
    }
};

// A mapped D3D pointer must be interpreted as CPU memory, regardless of the
// renderer's pixel-unpack/PBO state. Restore every state value touched here.
struct UploadState {
    using BindBuffer = void (APIENTRY*)(GLenum, GLuint);
    BindBuffer bind_buffer = gl_proc<BindBuffer>("glBindBuffer");
    GLint texture = 0, buffer = 0, alignment = 0, row_length = 0, skip_rows = 0, skip_pixels = 0, swap_bytes = 0;
    UploadState(GLuint target, GLint row_pixels) {
        require(bind_buffer != nullptr, "OpenGL buffer entry point is unavailable");
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGetIntegerv(kPixelUnpackBufferBinding, &buffer);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_pixels);
        glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swap_bytes);
        bind_buffer(kPixelUnpackBuffer, 0);
        glBindTexture(GL_TEXTURE_2D, target);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, row_pixels);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE);
    }
    ~UploadState() {
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, skip_rows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, skip_pixels);
        glPixelStorei(GL_UNPACK_SWAP_BYTES, swap_bytes);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
        bind_buffer(kPixelUnpackBuffer, static_cast<GLuint>(buffer));
    }
};

struct Crop {
    RECT client{};
    UINT x = 0, y = 0, width = 0, height = 0;
};

// On the first change after a static interval, Map(DO_NOT_WAIT) may still
// be busy. The last uploaded GL image remains independent of the D3D staging
// copy. During RDP testing WGC dated a repaint 25.1171 ms ahead of the
// local QPC at submission. Tolerate at most one 25 Hz refresh of lead, but
// never let a future timestamp extend the local 100 ms handoff deadline.
constexpr int64_t max_compositor_lead = 40 * 10000LL;
constexpr bool short_readback(const Crop& shown, const Crop& pending, int64_t shown_time,
    int64_t pending_time, int64_t submitted, int64_t now) {
    constexpr int64_t handoff_100ns = 100 * 10000LL;
    return shown_time > 0 && shown_time < pending_time && submitted > 0 && submitted <= now &&
        pending_time - submitted <= max_compositor_lead &&
        now - std::min(pending_time, submitted) < handoff_100ns &&
        shown.client.left == pending.client.left && shown.client.top == pending.client.top &&
        shown.client.right == pending.client.right && shown.client.bottom == pending.client.bottom &&
        shown.x == pending.x && shown.y == pending.y &&
        shown.width == pending.width && shown.height == pending.height;
}

// Regression: a single repaint after one idle second must not trip the
// host's 500 ms stale gate. Polling, a late dequeue, or a new crop must
// never renew the handoff budget.
static_assert([] {
    constexpr int64_t ms = 10000;
    constexpr auto repaint = 1001 * ms;
    constexpr Crop shown{{-960, 50, 0, 770}, 8, 31, 960, 720};
    constexpr auto reusable = [=](Crop next, int64_t timestamp, int64_t now) {
        return short_readback(shown, next, ms, timestamp, repaint + ms, now);
    };
    auto moved = shown, resized = shown, offset = shown;
    ++moved.client.left; ++moved.client.right;
    --resized.client.bottom; --resized.height;
    ++offset.y;
    constexpr auto submitted = repaint + ms;
    constexpr auto ahead = submitted + max_compositor_lead;
    return reusable(shown, repaint, repaint + 34 * ms) &&
        reusable(shown, submitted + 251171, submitted + 2743) &&
        reusable(shown, ahead, submitted + 100 * ms - 1) &&
        !reusable(shown, ahead, submitted + 100 * ms) &&
        !reusable(shown, ahead + 1, submitted + ms) &&
        !reusable(shown, INT64_MAX, submitted + ms) &&
        !reusable(moved, ahead, submitted + ms) &&
        !reusable(shown, repaint, submitted - 1) &&
        !reusable(shown, repaint, repaint + 100 * ms) &&
        !reusable(shown, repaint - 500 * ms, repaint + ms) &&
        !reusable(shown, ms, repaint + ms) &&
        !reusable(moved, repaint, repaint + ms) &&
        !reusable(resized, repaint, repaint + ms) &&
        !reusable(offset, repaint, repaint + ms);
}());

bool get_client(HWND hwnd, RECT& out) {
    RECT client{};
    POINT origin{};
    if (!GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &origin)) return false;
    if (client.right <= 0 || client.bottom <= 0) return false;
    out = {origin.x, origin.y, origin.x + client.right, origin.y + client.bottom};
    return true;
}

// Window WGC includes the visible non-client frame. Only accept geometry that
// can be matched exactly, never guess offsets during DPI/resize transitions.
bool client_crop(HWND hwnd, SizeInt32 size, Crop& crop) {
    if (!get_client(hwnd, crop.client)) return false;
    const LONG width = crop.client.right - crop.client.left;
    const LONG height = crop.client.bottom - crop.client.top;
    LONG x = 0, y = 0;
    if (width != size.Width || height != size.Height) {
        RECT bounds{};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) return false;
        if (bounds.right - bounds.left != size.Width || bounds.bottom - bounds.top != size.Height) return false;
        x = crop.client.left - bounds.left;
        y = crop.client.top - bounds.top;
    }
    if (x < 0 || y < 0 || x + width > size.Width || y + height > size.Height) return false;
    crop.x = static_cast<UINT>(x);
    crop.y = static_cast<UINT>(y);
    crop.width = static_cast<UINT>(width);
    crop.height = static_cast<UINT>(height);
    return true;
}

// An FP16 render target independent of the window's 8-bit WGL back buffer.
// Both transfers use identical shaders and scRGB data. Only compatibility
// mode reads GL pixels back to the CPU before submission to DXGI.
struct HdrTarget {
    using Generate = void (APIENTRY*)(GLsizei, GLuint*);
    using Delete = void (APIENTRY*)(GLsizei, const GLuint*);
    using Bind = void (APIENTRY*)(GLenum, GLuint);
    using Attach = void (APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
    using Check = GLenum (APIENTRY*)(GLenum);
    static constexpr GLenum fb = 0x8D40, draw = 0x8CA9, read = 0x8CA8, attachment = 0x8CE0;

    Generate gen = nullptr;
    Delete remove = nullptr;
    Bind bind = nullptr, bind_buffer = nullptr;
    Attach attach = nullptr;
    Check check = nullptr;
    GLuint texture = 0, fbo = 0;
    GLint old_read = 0, old_draw = 0;
    UINT width = 0, height = 0;
    bool bound = false, locked = false, ready = false;
    com_ptr<ID3D11Texture2D> gpu;
    HANDLE object = nullptr;
    std::vector<uint16_t> cpu;
    lumatape::HdrSwapchain output;

    void load() {
        gen = gl_proc<Generate>("glGenFramebuffers");
        remove = gl_proc<Delete>("glDeleteFramebuffers");
        bind = gl_proc<Bind>("glBindFramebuffer");
        bind_buffer = gl_proc<Bind>("glBindBuffer");
        attach = gl_proc<Attach>("glFramebufferTexture2D");
        check = gl_proc<Check>("glCheckFramebufferStatus");
        require(gen && remove && bind && bind_buffer && attach && check, "Missing HDR framebuffer entry points");
    }

    void unbind(const Interop& api, HANDLE owner) {
        if (bound) {
            bind(read, old_read);
            bind(draw, old_draw);
            bound = false;
        }
        if (locked) {
            check_win32(api.unlock(owner, 1, &object), "Unlock HDR output");
            locked = false;
        }
    }

    void reset(const Interop& api, HANDLE owner) {
        ready = false;
        unbind(api, owner);
        if (fbo) { remove(1, &fbo); fbo = 0; }
        if (object) {
            check_win32(api.unregister_object(owner, object), "Unregister HDR output");
            object = nullptr;
        }
        if (texture) { glDeleteTextures(1, &texture); texture = 0; }
        gpu = nullptr;
        cpu.clear();
        width = height = 0;
    }

    void begin(ID3D11Device* device, const Interop& api, HANDLE owner, UINT w, UINT h) {
        require(!bound && !locked && w && h && w <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
            h <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION, "Invalid HDR draw request");
        ready = false;
        const bool resized = w != width || h != height;
        if (resized) {
            reset(api, owner);
            load();
            gen(1, &fbo);
            glGenTextures(1, &texture);
            require(fbo && texture, "Cannot allocate HDR output names");
            if (owner) {
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = w;
                desc.Height = h;
                desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, gpu.put()));
                object = api.register_object(owner, gpu.get(), texture, GL_TEXTURE_2D, 0x0002 /* WGL_ACCESS_WRITE_DISCARD_NV */);
                require(object != nullptr, "Cannot register HDR render target");
            } else {
                cpu.resize(static_cast<size_t>(w) * h * 4);
                UploadState state(texture, 0);
                glTexImage2D(GL_TEXTURE_2D, 0, kRGBA16F, w, h, 0, GL_RGBA, kHalfFloat, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            }
        }
        if (owner) {
            check_win32(api.lock(owner, 1, &object), "Lock HDR output");
            locked = true;
        }
        glGetIntegerv(0x8CAA, &old_read);
        glGetIntegerv(0x8CA6, &old_draw);
        bind(fb, fbo);
        bound = true;
        if (resized) {
            attach(fb, attachment, GL_TEXTURE_2D, texture, 0);
            require(check(fb) == 0x8CD5, "HDR framebuffer is incomplete");
        }
        require(glGetError() == GL_NO_ERROR, "Cannot bind HDR target");
        width = w;
        height = h;
    }

    void finish(const Interop& api, HANDLE owner) {
        if (!bound) return;
        if (!owner) {
            constexpr GLenum keys[] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_PIXELS,
                GL_PACK_SKIP_ROWS, GL_PACK_SWAP_BYTES};
            GLint saved[5]{}, buffer = 0;
            glGetIntegerv(0x88ED, &buffer);
            bind_buffer(0x88EB, 0);
            for (int i = 0; i < 5; ++i) {
                glGetIntegerv(keys[i], &saved[i]);
                glPixelStorei(keys[i], i == 0 ? 1 : 0);
            }
            glReadPixels(0, 0, width, height, GL_RGBA, kHalfFloat, cpu.data());
            for (int i = 0; i < 5; ++i) glPixelStorei(keys[i], saved[i]);
            bind_buffer(0x88EB, buffer);
        }
        unbind(api, owner);
        require(glGetError() == GL_NO_ERROR, "HDR rendering or readback failed");
        ready = true;
    }
};

// Keep the stage prefix for localization and the specific failure in logs.
template<typename F>
void hdr_operation(const char* stage, F&& action) {
    try { action(); }
    catch (const winrt::hresult_error& e) {
        throw std::runtime_error(std::string(stage) + " (HRESULT " + std::to_string(static_cast<int32_t>(e.code())) + ")");
    }
    catch (const std::exception& e) { throw std::runtime_error(std::string(stage) + ": " + e.what()); }
}
} // namespace

struct VhsCapture {
    DWORD thread_id = GetCurrentThreadId();
    HGLRC gl_context = wglGetCurrentContext();
    HWND hwnd = nullptr;
    DWORD target_pid = 0, target_thread = 0;
    bool apartment_initialized = false;
    uint32_t transfer = VHS_CAPTURE_TRANSFER_GPU;
    int32_t update_interval_us = -1;
    Interop interop;
    HANDLE interop_device = nullptr, interop_object = nullptr;
    GLuint texture = 0;
    bool locked = false, valid_frame = false;
    UINT texture_width = 0, texture_height = 0;
    com_ptr<ID3D11Device> device;
    com_ptr<ID3D11DeviceContext> context;
    com_ptr<ID3D11Texture2D> shared_texture;
    IDirect3DDevice rt_device{nullptr};
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession session{nullptr};
    std::shared_ptr<std::atomic_bool> source_closed = std::make_shared<std::atomic_bool>(false);
    winrt::event_token closed_token{};
    bool closed_subscribed = false;
    lumatape::CaptureLifecycle lifecycle;
    lumatape::CaptureStop stop;
    std::exception_ptr stop_error;
    SizeInt32 pool_size{};
    Crop last_crop{};
    int64_t timestamp = 0;
    uint64_t serial = 0;
    RECT color_rect{};
    bool color_aware = false;
    lumatape::DisplayColor color{};
    HdrTarget hdr_target;

    DXGI_FORMAT format() const {
        return color.hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    }
    DirectXPixelFormat pool_format() const {
        return color.hdr ? DirectXPixelFormat::R16G16B16A16Float : DirectXPixelFormat::B8G8R8A8UIntNormalized;
    }
    UINT bytes_per_pixel() const { return color.hdr ? 8U : 4U; }

    int64_t next_color_check = 0;
    int64_t crop_mismatch_since = 0;
    Direct3D11CaptureFrame pending_frame{nullptr};
    Crop pending_crop{};
    int64_t pending_copy_started = 0, pending_timestamp = 0;
    VhsCaptureStats stats{sizeof(VhsCaptureStats), VHS_CAPTURE_TRANSFER_GPU, 0, 0, 0, 0};
    VhsCaptureTelemetryV1 telemetry = fresh_telemetry();
    int64_t acquire_started = 0, last_source_received = 0;

    void begin_telemetry() {
        const auto sequence = telemetry.acquire_sequence + 1;
        const auto uploads = telemetry.uploads_total;
        telemetry = fresh_telemetry();
        telemetry.acquire_sequence = sequence;
        telemetry.uploads_total = uploads;
        acquire_started = qpc_100ns();
    }

    void end_telemetry() {
        const auto now = qpc_100ns();
        telemetry.acquire_call_100ns = std::max<int64_t>(0, now - acquire_started);
        telemetry.source_serial = serial;
        telemetry.pending_readback = pending_frame ? 1 : 0;
        if (pending_frame) telemetry.pending_age_100ns = std::max<int64_t>(0, now - pending_copy_started);
        if (last_source_received) telemetry.source_idle_100ns = std::max<int64_t>(0, now - last_source_received);
    }

    bool compatibility() const { return transfer == VHS_CAPTURE_TRANSFER_COMPATIBILITY; }

    void check_context() const {
        require(GetCurrentThreadId() == thread_id && wglGetCurrentContext() == gl_context && gl_context,
            "Capture must be used on its creating thread with the original OpenGL context current");
    }

    lumatape::CaptureLifecycle::Call enter() {
        check_context();
        return lumatape::CaptureLifecycle::Call(lifecycle);
    }

    void unlock() {
        if (!locked) return;
        if (!compatibility()) check_win32(interop.unlock(interop_device, 1, &interop_object), "wglDXUnlockObjectsNV");
        locked = false;
    }

    void destroy_texture() {
        unlock();
        if (interop_object) {
            check_win32(interop.unregister_object(interop_device, interop_object), "wglDXUnregisterObjectNV");
            interop_object = nullptr;
        }
        if (texture) { glDeleteTextures(1, &texture); texture = 0; }
        shared_texture = nullptr;
        texture_width = texture_height = 0;
        valid_frame = false;
    }

    void create_texture(UINT width, UINT height, bool* registration_refused = nullptr) {
        if (width == texture_width && height == texture_height && texture && (compatibility() || interop_object)) return;
        destroy_texture();
        D3D11_TEXTURE2D_DESC description{};
        description.Width = width;
        description.Height = height;
        description.MipLevels = description.ArraySize = 1;
        description.Format = format();
        description.SampleDesc.Count = 1;
        description.Usage = compatibility() ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
        description.BindFlags = compatibility() ? 0 : D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        description.CPUAccessFlags = compatibility() ? D3D11_CPU_ACCESS_READ : 0;
        // No CPU staging, keyed mutex or explicit shared handle is needed for
        // NV_DX_interop2 with an ID3D11Texture2D owned by this D3D device.
        winrt::check_hresult(device->CreateTexture2D(&description, nullptr, shared_texture.put()));
        glGenTextures(1, &texture);
        require(texture != 0, "OpenGL failed to allocate an interop texture name");
        if (compatibility()) {
            require(glGetError() == GL_NO_ERROR, "OpenGL has an error before compatibility texture allocation");
            {
                UploadState state(texture, 0);
                glTexImage2D(GL_TEXTURE_2D, 0, color.hdr ? kRGBA16F : kRGBA8, width, height, 0,
                    color.hdr ? GL_RGBA : kBGRA, color.hdr ? kHalfFloat : GL_UNSIGNED_BYTE, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kClampToEdge);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kClampToEdge);
            }
            require(glGetError() == GL_NO_ERROR, "OpenGL compatibility texture allocation failed");
            texture_width = width;
            texture_height = height;
            return;
        }
        interop_object = interop.register_object(interop_device, shared_texture.get(), texture, GL_TEXTURE_2D, kReadOnly);
        if (!interop_object && registration_refused) *registration_refused = true;
        require(interop_object != nullptr, "D3D11 capture texture registration with OpenGL failed; use Lightweight");
        check_win32(interop.lock(interop_device, 1, &interop_object), "Initial wglDXLockObjectsNV");
        locked = true;
        GLint old_texture = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kClampToEdge);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kClampToEdge);
        GLint actual_width = 0, actual_height = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actual_width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actual_height);
        GLint red_bits = 0, red_type = 0;
        if (color.hdr) {
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_SIZE, &red_bits);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, 0x8C10 /* GL_TEXTURE_RED_TYPE */, &red_type);
        }
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(old_texture));
        unlock();
        require(!color.hdr || (red_bits == 16 && red_type == GL_FLOAT), "Capture texture is not FP16");
        require(actual_width == static_cast<GLint>(width) && actual_height == static_cast<GLint>(height),
            "OpenGL interop texture dimensions did not match the D3D11 resource");
        texture_width = width;
        texture_height = height;
    }

    void select_device() {
        com_ptr<IDXGIFactory1> factory;
        winrt::check_hresult(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void()));
        std::vector<com_ptr<IDXGIAdapter1>> adapters;
        const HMONITOR preferred_monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        for (UINT index = 0;; ++index) {
            com_ptr<IDXGIAdapter1> adapter;
            const HRESULT result = factory->EnumAdapters1(index, adapter.put());
            if (result == DXGI_ERROR_NOT_FOUND) break;
            winrt::check_hresult(result);
            DXGI_ADAPTER_DESC1 desc{};
            winrt::check_hresult(adapter->GetDesc1(&desc));
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            bool preferred = false;
            for (UINT output_index = 0;; ++output_index) {
                com_ptr<IDXGIOutput> output;
                const HRESULT output_result = adapter->EnumOutputs(output_index, output.put());
                if (output_result == DXGI_ERROR_NOT_FOUND) break;
                winrt::check_hresult(output_result);
                DXGI_OUTPUT_DESC output_desc{};
                winrt::check_hresult(output->GetDesc(&output_desc));
                if (output_desc.Monitor == preferred_monitor) preferred = true;
            }
            if (preferred) adapters.insert(adapters.begin(), adapter);
            else adapters.push_back(adapter);
        }
        bool probed_device = false;
        bool only_sharing_refusals = true;
        require(glGetError() == GL_NO_ERROR, "OpenGL error before capture adapter probe");
        for (const auto& adapter : adapters) {
            const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
            const HRESULT result = D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 1, D3D11_SDK_VERSION,
                device.put(), nullptr, context.put());
            if (FAILED(result)) { device = nullptr; context = nullptr; continue; }
            probed_device = true;
            // WGC's internal worker and the host rendering thread share this
            // D3D device. Immediate-context access needs explicit protection.
            const auto multithread = context.as<ID3D11Multithread>();
            multithread->SetMultithreadProtected(TRUE);
            require(multithread->GetMultithreadProtected(), "D3D11 multithread protection is unavailable");
            if (!compatibility()) {
                interop_device = interop.open(device.get());
                if (!interop_device) {
                    winrt::check_hresult(device->GetDeviceRemovedReason());
                    device = nullptr;
                    context = nullptr;
                    continue;
                }
            }
            bool registration_refused = false;
            try {
                // Opening a device alone is insufficient on hybrid-GPU systems:
                // actually register, lock and unlock the exact capture and (for HDR) render formats.
                create_texture(2, 2, &registration_refused);
                if (color.hdr) {
                    hdr_target.begin(device.get(), interop, interop_device, 2, 2);
                    hdr_target.reset(interop, interop_device);
                }
                destroy_texture();
                return;
            } catch (...) {
                if (!registration_refused) only_sharing_refusals = false;
                // If cleanup itself fails, do not continue with unsafe ownership.
                hdr_target.reset(interop, interop_device);
                destroy_texture();
                // A failed GL registration or framebuffer probe can leave
                // errors on this same context for the next adapter/transfer.
                for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
                winrt::check_hresult(device->GetDeviceRemovedReason());
                if (interop_device) check_win32(interop.close(interop_device), "wglDXCloseDeviceNV after probe");
                interop_device = nullptr;
                context = nullptr;
                device = nullptr;
            }
        }
        require(probed_device, "No hardware D3D11 device is available for capture");
        if (color.hdr) throw std::runtime_error(compatibility() ?
            "Cannot prepare HDR capture on a source display: FP16 compatibility textures unavailable" :
            "Cannot prepare HDR capture on a source display: FP16 GPU interop unavailable");
        // A missing extension and a rejected device/texture are different.
        // Only a narrow refusal by every usable device allows an Auto retry.
        // Allocation, lock, validation or cleanup errors must remain visible.
        if (!compatibility() && only_sharing_refusals)
            throw std::runtime_error("BGRA GPU sharing refused on all available adapters");
        throw std::runtime_error(compatibility() ?
            "No hardware D3D11 adapter supports the compatibility staging/GL texture path" :
            "No hardware D3D11 adapter can share BGRA textures with the current OpenGL context; use Lightweight");
    }

    void open(HWND target, uint32_t requested_transfer) {
        check_context();
        require(requested_transfer == VHS_CAPTURE_TRANSFER_GPU || requested_transfer == VHS_CAPTURE_TRANSFER_COMPATIBILITY,
            "Unknown capture transfer mode");
        transfer = requested_transfer;
        stats.transfer = requested_transfer;
        hwnd = target;
        require(IsWindow(hwnd) && GetAncestor(hwnd, GA_ROOT) == hwnd, "Select an existing top-level game window");
        target_thread = GetWindowThreadProcessId(hwnd, &target_pid);
        require(target_pid && target_pid != GetCurrentProcessId(), "The application cannot capture its own window");
        RECT client{};
        require(get_client(hwnd, client), "The selected game has no visible client area");
        color = lumatape::display_color(client);
        require(color_aware || !color.hdr, "Full mode supports SDR only; HDR is active on a source display");
        color_rect = client;
        next_color_check = qpc_100ns() + 10000000LL;
        const HRESULT apartment = RoInitialize(RO_INIT_MULTITHREADED);
        if (apartment != RPC_E_CHANGED_MODE) {
            winrt::check_hresult(apartment);
            apartment_initialized = true;
        }
        require(GraphicsCaptureSession::IsSupported(), "Windows Graphics Capture is unavailable on this system");
        require(ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsCursorCaptureEnabled"),
            "Full mode requires Windows 10 version 2004 (build 19041) or newer to avoid a double cursor");
        if (!compatibility()) interop.load();
        select_device();
        const auto dxgi_device = device.as<IDXGIDevice>();
        com_ptr<IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi_device.get(), inspectable.put()));
        rt_device = inspectable.as<IDirect3DDevice>();
        const auto factory = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        winrt::check_hresult(factory->CreateForWindow(hwnd, winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(item)));
        const auto closed = source_closed;
        closed_token = item.Closed([closed](auto const&, auto const&) { closed->store(true); });
        closed_subscribed = true;
        pool_size = item.Size();
        require(pool_size.Width > 0 && pool_size.Height > 0, "Capture source has an empty size");
        auto start = [&] {
            pool = Direct3D11CaptureFramePool::CreateFreeThreaded(rt_device, pool_format(), kBuffers, pool_size);
            session = pool.CreateCaptureSession(item);
            session.IsCursorCaptureEnabled(false);
            require(!session.IsCursorCaptureEnabled(), "Windows did not disable cursor capture");
            // The CPU path also needs a fresh source at each presentation. Its
            // transfer rate is bounded by the host, with one readback in flight.
            update_interval_us = configure_capture_interval(session);
            session.StartCapture();
        };
        if (color.hdr) hdr_operation("Cannot prepare HDR capture on a source display", start);
        else start();
    }

    bool finish_readback(const RECT& current_client) {
        if (!pending_frame) return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const int64_t map_started = qpc_100ns();
        const HRESULT result = context->Map(shared_texture.get(), 0, D3D11_MAP_READ,
            D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        telemetry.map_call_100ns += std::max<int64_t>(0, qpc_100ns() - map_started);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING) {
            winrt::check_hresult(device->GetDeviceRemovedReason());
            require(map_started - pending_copy_started < 20000000LL, "Compatibility readback stalled for two seconds");
            return false;
        }
        winrt::check_hresult(result);
        const bool geometry_matches = current_client.right - current_client.left == static_cast<LONG>(texture_width) &&
            current_client.bottom - current_client.top == static_cast<LONG>(texture_height);
        int64_t map_ready = 0, upload_elapsed = 0;
        {
            struct Unmap {
                ID3D11DeviceContext* context;
                ID3D11Texture2D* texture;
                int64_t* elapsed;
                void finish() {
                    const auto started = qpc_100ns();
                    context->Unmap(texture, 0);
                    context = nullptr;
                    *elapsed += std::max<int64_t>(0, qpc_100ns() - started);
                }
                ~Unmap() { if (context) context->Unmap(texture, 0); }
            } unmap{context.get(), shared_texture.get(), &telemetry.unmap_call_100ns};
            map_ready = qpc_100ns();
            require(mapped.pData && mapped.RowPitch >= texture_width * bytes_per_pixel() && mapped.RowPitch % bytes_per_pixel() == 0,
                "Unexpected compatibility readback row pitch");
            if (geometry_matches) {
                const int64_t prepare_started = qpc_100ns();
                require(glGetError() == GL_NO_ERROR, "OpenGL has an error before compatibility upload");
                int64_t restore_started = 0;
                {
                    UploadState state(texture, static_cast<GLint>(mapped.RowPitch / bytes_per_pixel()));
                    const int64_t upload_started = qpc_100ns();
                    telemetry.gl_prepare_100ns += std::max<int64_t>(0, upload_started - prepare_started);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, texture_width, texture_height,
                        color.hdr ? GL_RGBA : kBGRA, color.hdr ? kHalfFloat : GL_UNSIGNED_BYTE, mapped.pData);
                    upload_elapsed = qpc_100ns() - upload_started;
                    telemetry.upload_call_100ns += std::max<int64_t>(0, upload_elapsed);
                    ++telemetry.uploads_this_acquire;
                    ++telemetry.uploads_total;
                    restore_started = qpc_100ns();
                }
                require(glGetError() == GL_NO_ERROR, "OpenGL compatibility upload failed");
                telemetry.gl_restore_100ns += std::max<int64_t>(0, qpc_100ns() - restore_started);
            }
            unmap.finish();
        }
        const int64_t transfer_elapsed = qpc_100ns() - map_started;
        // Map ready proves the GPU copy completed. Only now return its source
        // buffer to WGC; the uploaded GL texture no longer depends on that frame.
        const auto close_started = qpc_100ns();
        pending_frame.Close();
        pending_frame = nullptr;
        telemetry.frame_close_100ns += std::max<int64_t>(0, qpc_100ns() - close_started);
        if (!geometry_matches) { valid_frame = false; return false; }
        stats = {sizeof(stats), transfer, std::max<int64_t>(0, map_ready - pending_copy_started),
            std::max<int64_t>(0, upload_elapsed), std::max<int64_t>(0, transfer_elapsed),
            static_cast<uint64_t>(texture_width) * texture_height * bytes_per_pixel()};
        timestamp = pending_timestamp;
        last_crop = pending_crop;
        valid_frame = true;
        ++serial;
        return true;
    }

    int32_t acquire_compatibility(VhsCaptureFrame& out, const RECT& current_client, int64_t now) {
        bool updated = finish_readback(current_client);
        uint32_t dropped = 0;
        // Exactly one readback may be in flight. A busy Map returns immediately;
        // the two-buffer WGC pool is the only upstream queue, with bounded drain.
        if (!pending_frame) {
            Direct3D11CaptureFrame latest{nullptr};
            for (int i = 0; i < kBuffers; ++i) {
                auto frame = pool.TryGetNextFrame();
                if (!frame) break;
                if (latest) { latest.Close(); ++dropped; }
                latest = std::move(frame);
            }
            if (latest) {
                last_source_received = qpc_100ns();
                telemetry.incoming_age_100ns = std::max<int64_t>(0,
                    last_source_received - latest.SystemRelativeTime().count());
                const auto size = latest.ContentSize();
                if (size.Width <= 0 || size.Height <= 0) { latest.Close(); valid_frame = false; return 0; }
                if (size.Width != pool_size.Width || size.Height != pool_size.Height) {
                    latest.Close();
                    latest = nullptr;
                    valid_frame = false;
                    pool.Recreate(rt_device, pool_format(), kBuffers, size);
                    pool_size = size;
                    return 0;
                }
                Crop crop{};
                if (!client_crop(hwnd, size, crop)) {
                    latest.Close();
                    valid_frame = false;
                    if (!crop_mismatch_since) crop_mismatch_since = now;
                    require(now - crop_mismatch_since < 20000000LL,
                        "Cannot align captured content with the game client area; use borderless mode or Lightweight");
                    return 0;
                }
                crop_mismatch_since = 0;
                const auto access = latest.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
                com_ptr<ID3D11Texture2D> source;
                winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), source.put_void()));
                D3D11_TEXTURE2D_DESC source_desc{};
                source->GetDesc(&source_desc);
                require(source_desc.Format == format() && source_desc.SampleDesc.Count == 1 &&
                    crop.x + crop.width <= source_desc.Width && crop.y + crop.height <= source_desc.Height,
                    "Capture returned an unexpected texture format or size");
                create_texture(crop.width, crop.height);
                const D3D11_BOX box{crop.x, crop.y, 0, crop.x + crop.width, crop.y + crop.height, 1};
                pending_copy_started = qpc_100ns();
                pending_timestamp = latest.SystemRelativeTime().count();
                pending_crop = crop;
                pending_frame = std::move(latest);
                context->CopySubresourceRegion(shared_texture.get(), 0, 0, 0, 0, source.get(), 0, &box);
                const auto flush_started = qpc_100ns();
                telemetry.copy_submit_100ns += std::max<int64_t>(0, flush_started - pending_copy_started);
                context->Flush();
                telemetry.flush_call_100ns += std::max<int64_t>(0, qpc_100ns() - flush_started);
                winrt::check_hresult(device->GetDeviceRemovedReason());
                // A completed entry readback has already uploaded this acquire's
                // image. Keep the next copy in flight instead of immediately
                // uploading a second image that overwrites an unpresented first
                // one. Startup can still complete its first copy without delay.
                if (!updated) updated = finish_readback(current_client);
            }
        }
        if (!valid_frame) return 0;
        if (current_client.right - current_client.left != static_cast<LONG>(texture_width) ||
            current_client.bottom - current_client.top != static_cast<LONG>(texture_height)) {
            valid_frame = false;
            return 0;
        }
        // This is a logical ownership guard; only GPU mode takes an NV lock.
        locked = true;
        // Keep the actual uploaded crop for the pending-copy geometry check.
        out = {sizeof(out), texture, texture_width, texture_height,
            current_client.left, current_client.top, updated ? 1U : 0U, dropped,
            timestamp, std::max<int64_t>(0, qpc_100ns() - timestamp), serial};
        return 1;
    }

    int32_t acquire(VhsCaptureFrame& out) {
        require(!locked && !hdr_target.locked, "Release the previous capture texture before acquiring another frame");
        hdr_target.ready = false;
        // An empty frame pool is valid for static content, but not permission
        // to keep displaying a texture after the capture device was removed.
        winrt::check_hresult(device->GetDeviceRemovedReason());
        DWORD pid = 0;
        const DWORD target_tid = GetWindowThreadProcessId(hwnd, &pid);
        require(!source_closed->load() && IsWindow(hwnd) && pid == target_pid && target_tid == target_thread,
            "The captured game window has closed");
        if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) { valid_frame = false; return 0; }
        RECT current_client{};
        if (!get_client(hwnd, current_client)) { valid_frame = false; return 0; }
        const int64_t now = qpc_100ns();
        if (!EqualRect(&current_client, &color_rect) || now >= next_color_check) {
            const auto next = lumatape::display_color(current_client);
            if (next.hdr != color.hdr || (next.hdr && next.white_milli != color.white_milli)) {
                // Invalidate both CPU readback and repeat paths. No frame has
                // been acquired yet. The host can safely retire the session.
                valid_frame = false;
                require(color_aware, "Full mode supports SDR only; HDR is active on a source display");
                return 2;
            }
            color_rect = current_client;
            next_color_check = now + 10000000LL;
        }
        if (compatibility()) return acquire_compatibility(out, current_client, now);
        uint32_t dropped = 0;
        Direct3D11CaptureFrame latest{nullptr};
        // Bounded drain: there are only two capture buffers. No callback queue,
        // unbounded polling, frame wait, CPU readback or busy loop.
        for (int i = 0; i < kBuffers; ++i) {
            auto frame = pool.TryGetNextFrame();
            if (!frame) break;
            if (latest) { latest.Close(); ++dropped; }
            latest = std::move(frame);
        }
        bool updated = false;
        if (latest) {
            last_source_received = qpc_100ns();
            const auto received_timestamp = latest.SystemRelativeTime().count();
            telemetry.incoming_age_100ns = std::max<int64_t>(0, last_source_received - received_timestamp);
            const auto size = latest.ContentSize();
            if (size.Width <= 0 || size.Height <= 0) { latest.Close(); valid_frame = false; return 0; }
            if (size.Width != pool_size.Width || size.Height != pool_size.Height) {
                // Growing content is clipped by the old pool; shrinking content
                // leaves undefined margins. Discard both and wait for a fresh size.
                latest.Close();
                latest = nullptr;
                valid_frame = false;
                pool.Recreate(rt_device, pool_format(), kBuffers, size);
                pool_size = size;
                return 0;
            }
            Crop crop{};
            if (!client_crop(hwnd, size, crop)) {
                latest.Close();
                valid_frame = false;
                if (!crop_mismatch_since) crop_mismatch_since = now;
                require(now - crop_mismatch_since < 20000000LL,
                    "Cannot align captured content with the game client area; use borderless mode or Lightweight");
                return 0;
            }
            crop_mismatch_since = 0;
            const auto access = latest.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            com_ptr<ID3D11Texture2D> source;
            winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), source.put_void()));
            D3D11_TEXTURE2D_DESC source_desc{};
            source->GetDesc(&source_desc);
            require(source_desc.Format == format() && source_desc.SampleDesc.Count == 1 &&
                crop.x + crop.width <= source_desc.Width && crop.y + crop.height <= source_desc.Height,
                "Capture returned an unexpected texture format or size");
            create_texture(crop.width, crop.height);
            const D3D11_BOX box{crop.x, crop.y, 0, crop.x + crop.width, crop.y + crop.height, 1};
            const auto copy_started = qpc_100ns();
            context->CopySubresourceRegion(shared_texture.get(), 0, 0, 0, 0, source.get(), 0, &box);
            const auto flush_started = qpc_100ns();
            telemetry.copy_submit_100ns = std::max<int64_t>(0, flush_started - copy_started);
            context->Flush();
            telemetry.flush_call_100ns = std::max<int64_t>(0, qpc_100ns() - flush_started);
            winrt::check_hresult(device->GetDeviceRemovedReason());
            // WGL lock transfers ownership and synchronizes the GPU copy before
            // GL samples it. Keep the WGC frame alive until that handoff completes.
            check_win32(interop.lock(interop_device, 1, &interop_object), "wglDXLockObjectsNV");
            locked = true;
            timestamp = received_timestamp;
            source = nullptr;
            const auto close_started = qpc_100ns();
            latest.Close();
            telemetry.frame_close_100ns = std::max<int64_t>(0, qpc_100ns() - close_started);
            valid_frame = true;
            last_crop = crop;
            ++serial;
            updated = true;
        } else {
            if (!valid_frame) return 0;
            // Never stretch a previous frame into newly resized source geometry.
            if (current_client.right - current_client.left != static_cast<LONG>(texture_width) ||
                current_client.bottom - current_client.top != static_cast<LONG>(texture_height)) {
                valid_frame = false;
                return 0;
            }
            check_win32(interop.lock(interop_device, 1, &interop_object), "wglDXLockObjectsNV (repeat frame)");
            locked = true;
            last_crop.client = current_client;
        }
        out = {sizeof(out), texture, texture_width, texture_height,
            last_crop.client.left, last_crop.client.top, updated ? 1U : 0U, dropped,
            timestamp, std::max<int64_t>(0, qpc_100ns() - timestamp), serial};
        return 1;
    }

    // Called with no further acquisition in flight. Only the WGC objects
    // are agile. GL locks, DXGI output and device cleanup stay on the owner.
    static unsigned __stdcall stop_wgc(void* data) noexcept {
        auto& self = *static_cast<VhsCapture*>(data);
        const auto attempt = [&self](auto&& action) noexcept {
            try { action(); }
            catch (...) {
                if (!self.stop_error) self.stop_error = std::current_exception();
            }
        };
        const auto hr = RoInitialize(RO_INIT_MULTITHREADED);
        if (FAILED(hr)) {
            attempt([&] { winrt::check_hresult(hr); });
            return 1;
        }
        // A disappearing HWND and the WGC Closed event are asynchronous.
        // On a fast teardown (notably swap interval 0) Windows can still be
        // closing this capture itself. Give it a bounded chance to deliver
        // Closed before revoking the handler and issuing our own Stop RPC.
        if (self.closed_subscribed && self.session && !IsWindow(self.hwnd)) {
            const auto deadline = GetTickCount64() + 200;
            while (!self.source_closed->load() && GetTickCount64() < deadline) Sleep(2);
        }
        if (self.closed_subscribed) {
            attempt([&] { self.item.Closed(self.closed_token); });
            self.closed_subscribed = false;
        }
        // Release the last CPU staging source BEFORE stopping the producer.
        if (self.pending_frame) {
            attempt([&] { self.pending_frame.Close(); });
            self.pending_frame = nullptr;
        }
        if (self.session) {
            attempt([&] { self.session.Close(); });
            self.session = nullptr;
        }
        if (self.pool) {
            attempt([&] { self.pool.Close(); });
            self.pool = nullptr;
        }
        self.item = nullptr;
        RoUninitialize();
        return 0;
    }

    void close() {
        require(GetCurrentThreadId() == thread_id, "Close capture on its creating thread");
        if (interop_device || interop_object || texture || locked) check_context();
        const lumatape::CaptureLifecycle::Call closing(lifecycle, true);
        std::exception_ptr first_failure;
        const auto attempt = [&first_failure](auto&& action) {
            try { action(); return true; }
            catch (...) {
                if (!first_failure) first_failure = std::current_exception();
                return false;
            }
        };
        // A timed-out stop owns only the agile WGC objects. Do not read,
        // mutate or destroy any of them until its thread has exited.
        if (stop.pending() || session || pool || item || pending_frame) {
            if (!stop.pending() && context) context->Flush();
            stop.run(stop_wgc, this);
            if (stop_error) {
                first_failure = std::exchange(stop_error, nullptr);
                if (session || pool || item || pending_frame) std::rethrow_exception(first_failure);
            }
        }
        // Always stop acquisition even if session close reports an error. GPU
        // resources, however, MUST remain alive if ownership release fails.
        // Never delete a locked or still-registered resource to force cleanup.
        const bool hdr_released = attempt([&] { hdr_target.reset(interop, interop_device); });
        attempt([&] { hdr_target.output.close(); });
        if (attempt([&] { destroy_texture(); }) && hdr_released) {
            if (interop_device && attempt([&] {
                check_win32(interop.close(interop_device), "wglDXCloseDeviceNV");
            })) interop_device = nullptr;
            if (!interop_device) {
                rt_device = nullptr;
                context = nullptr;
                device = nullptr;
                if (apartment_initialized) { RoUninitialize(); apartment_initialized = false; }
            }
        }
        if (first_failure) std::rethrow_exception(first_failure);
    }

    // Destruction is allowed only after explicit cleanup. Failed GPU ownership
    // release retains this entire object so its COM members cannot be destroyed.
    ~VhsCapture() = default;
};

uint32_t VHS_CALL vhs_capture_abi_version(void) { return 1; }

int32_t VHS_CALL vhs_capture_interval_us(VhsCapture* capture) {
    if (!capture || capture->thread_id != GetCurrentThreadId() || capture->gl_context != wglGetCurrentContext() ||
        !capture->lifecycle.accepts())
        return -1;
    return capture->update_interval_us;
}

int32_t VHS_CALL vhs_capture_open(uintptr_t hwnd, VhsCapture** out_capture, char* error, uint32_t capacity) {
    return vhs_capture_open_ex(hwnd, VHS_CAPTURE_TRANSFER_GPU, out_capture, error, capacity);
}

int32_t VHS_CALL vhs_capture_open_ex(uintptr_t hwnd, uint32_t transfer, VhsCapture** out_capture, char* error, uint32_t capacity) {
    return vhs_capture_open_color(hwnd, transfer, nullptr, out_capture, error, capacity);
}

int32_t VHS_CALL vhs_capture_open_color(uintptr_t hwnd, uint32_t transfer, uint32_t* white_milli,
    VhsCapture** out_capture, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(out_capture != nullptr && *out_capture == nullptr, "Output capture handle must point to NULL");
        require(transfer == VHS_CAPTURE_TRANSFER_GPU || transfer == VHS_CAPTURE_TRANSFER_COMPATIBILITY,
            "Unknown capture transfer mode");
        auto capture = std::make_unique<VhsCapture>();
        capture->color_aware = white_milli != nullptr;
        try { capture->open(reinterpret_cast<HWND>(hwnd), transfer); }
        catch (...) {
            const auto open_failure = std::current_exception();
            try { capture->close(); }
            catch (...) {
                // The error boundary reports cleanup failure, and the host can
                // retry Close. Never unload the DLL with this live handle.
                *out_capture = capture.release();
                throw;
            }
            std::rethrow_exception(open_failure);
        }
        if (white_milli) *white_milli = capture->color.hdr ? capture->color.white_milli : 0;
        *out_capture = capture.release();
        return 1;
    });
}

int32_t VHS_CALL vhs_capture_get_stats(VhsCapture* capture, VhsCaptureStats* stats, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture && stats && stats->struct_size == sizeof(VhsCaptureStats), "Invalid capture handle or statistics ABI size");
        const auto call = capture->enter();
        *stats = capture->stats;
        return 1;
    });
}

int32_t VHS_CALL vhs_capture_get_telemetry_v1(VhsCapture* capture, VhsCaptureTelemetryV1* telemetry,
    char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture && telemetry && telemetry->struct_size == sizeof(VhsCaptureTelemetryV1),
            "Invalid capture handle or telemetry v1 ABI size");
        const auto call = capture->enter();
        *telemetry = capture->telemetry;
        return 1;
    });
}

int32_t VHS_CALL vhs_capture_acquire(VhsCapture* capture, VhsCaptureFrame* frame, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture && frame && frame->struct_size == sizeof(VhsCaptureFrame), "Invalid capture handle or frame ABI size");
        const auto call = capture->enter();
        capture->begin_telemetry();
        try {
            const auto result = capture->acquire(*frame);
            capture->end_telemetry();
            return result;
        } catch (...) {
            capture->end_telemetry();
            throw;
        }
    });
}

int32_t VHS_CALL vhs_capture_can_reuse_idle(VhsCapture* capture, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture != nullptr, "Capture handle is NULL");
        const auto call = capture->enter();
        require(capture->locked, "Idle reuse must be checked before releasing the acquired texture");
        winrt::check_hresult(capture->device->GetDeviceRemovedReason());
        DWORD pid = 0;
        const DWORD tid = GetWindowThreadProcessId(capture->hwnd, &pid);
        RECT current_client{};
        return capture->valid_frame &&
            !capture->source_closed->load() && IsWindow(capture->hwnd) &&
            pid == capture->target_pid && tid == capture->target_thread &&
            IsWindowVisible(capture->hwnd) && !IsIconic(capture->hwnd) &&
            get_client(capture->hwnd, current_client) && EqualRect(&current_client, &capture->last_crop.client) &&
            (!capture->pending_frame || short_readback(capture->last_crop, capture->pending_crop,
                capture->timestamp, capture->pending_timestamp, capture->pending_copy_started, qpc_100ns())) ? 1 : 0;
    });
}

int32_t VHS_CALL vhs_capture_begin_hdr(VhsCapture* capture, uintptr_t overlay, uint32_t width,
    uint32_t height, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture != nullptr, "Capture handle is NULL");
        const auto call = capture->enter();
        require(capture->color.hdr && capture->locked, "HDR output requires an acquired HDR frame");
        const auto window = reinterpret_cast<HWND>(overlay);
        DWORD pid = 0;
        require(window && GetWindowThreadProcessId(window, &pid) == capture->thread_id &&
            pid == GetCurrentProcessId(), "Invalid HDR overlay");
        auto& target = capture->hdr_target;
        hdr_operation("Cannot prepare HDR output", [&] {
            target.output.prepare(capture->device.get(), window, width, height);
            try { target.begin(capture->device.get(), capture->interop, capture->interop_device, width, height); }
            catch (...) {
                target.unbind(capture->interop, capture->interop_device);
                throw;
            }
        });
        return 1;
    });
}

int32_t VHS_CALL vhs_capture_present_hdr(VhsCapture* capture, uint32_t vsync, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture != nullptr, "Capture handle is NULL");
        const auto call = capture->enter();
        require(!capture->locked && capture->hdr_target.ready && vsync <= 1, "No completed HDR frame");
        auto& target = capture->hdr_target;
        target.ready = false;
        hdr_operation("Cannot prepare HDR output", [&] {
            target.output.present(capture->context.get(), target.gpu.get(),
                capture->compatibility() ? target.cpu.data() : nullptr, vsync != 0);
        });
        return 1;
    });
}

int32_t VHS_CALL vhs_capture_release(VhsCapture* capture, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture != nullptr, "Capture handle is NULL");
        const auto call = capture->enter();
        auto& target = capture->hdr_target;
        std::exception_ptr failure;
        try {
            if (target.bound || target.locked) hdr_operation("Cannot prepare HDR output", [&] {
                if (target.bound) target.finish(capture->interop, capture->interop_device);
                else target.unbind(capture->interop, capture->interop_device);
            });
        } catch (...) { failure = std::current_exception(); }
        try { capture->unlock(); }
        catch (...) { if (!failure) failure = std::current_exception(); }
        if (failure) {
            target.ready = false;
            std::rethrow_exception(failure);
        }
        return 1;
    });
}

int32_t VHS_CALL vhs_capture_close(VhsCapture** capture, char* error, uint32_t capacity) {
    return boundary(error, capacity, [&]() -> int32_t {
        require(capture != nullptr, "Capture handle pointer is NULL");
        if (!*capture) return 1;
        (*capture)->close();
        delete *capture;
        *capture = nullptr;
        return 1;
    });
}
