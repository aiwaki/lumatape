#pragma once
#include <dxgi.h>
#include "../direct_frame.h"
#include <atomic>
#include <cstdint>

// The render thread owns this session. Each participant writes only its own
// HWND. The protocol exchanges integers, never pointers or graphics handles.
namespace lt {
struct HostKeys {
    const wchar_t *host, *target, *command, *result;
    unsigned windowed, exclusive;
};
constexpr HostKeys d3d9{L"LumaTape.D3D9.Host.v2", L"LumaTape.D3D9.Target.v2",
                        L"LumaTape.D3D9.Command.v2", L"LumaTape.D3D9.Result.v2", 9, 10};
constexpr HostKeys d3d11{L"LumaTape.D3D11.Host.v2", L"LumaTape.D3D11.Target.v2",
                         L"LumaTape.D3D11.Command.v2", L"LumaTape.D3D11.Result.v2", 1, 2};
constexpr HostKeys d3d12{L"LumaTape.D3D12.Host.v2", L"LumaTape.D3D12.Target.v2",
                         L"LumaTape.D3D12.Command.v2", L"LumaTape.D3D12.Result.v2", 6, 7};
constexpr HostKeys opengl{L"LumaTape.OpenGL.Host.v2", L"LumaTape.OpenGL.Target.v2",
                          L"LumaTape.OpenGL.Command.v2", L"LumaTape.OpenGL.Result.v2", 11, 11};
class Host {
    const HostKeys keys;
    HWND hwnd = nullptr, controller = nullptr;
    HANDLE id = nullptr;
    ULONGLONG scanAfter = 0;
    uintptr_t pending = 0, pendingChain = 0;

    bool owns() const { return hwnd && GetPropW(hwnd,keys.host)==id; }
    void publish(uintptr_t ticket, unsigned status) {
        SetPropW(hwnd,keys.result,HANDLE((GetTickCount64()<<32) | (ticket & generationMask) | status));
    }
public:
    const DWORD thread = GetCurrentThreadId();
    explicit Host(HostKeys k) : keys(k) {}
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    ~Host() { detach(); }
    void cancel() { pending = 0; }
    // A public plug-in callback does not own Present. Publish only after
    // the paired completion, while the same controller command is live.
    void acknowledge(uintptr_t ticket, bool fullscreen, bool failed = false) {
        if (!owns()) return;
        if (!ticket || DWORD(command()) != DWORD(ticket)) {
            RemovePropW(hwnd,keys.result);
            return;
        }
        publish(ticket,failed ? 4u : (fullscreen ? keys.exclusive : keys.windowed));
    }
    void detach() {
        if (owns()) {
            RemovePropW(hwnd,keys.result);
            RemovePropW(hwnd,keys.host);
        }
        hwnd = nullptr;
        cancel();
    }
    HRESULT attach(HWND w) {
        DWORD pid = 0;
        if (!w || !GetWindowThreadProcessId(w,&pid) || pid!=GetCurrentProcessId()) return E_INVALIDARG;
        if (hwnd==w && owns()) return S_OK;
        detach();
        if (GetPropW(w,keys.host)) return DXGI_ERROR_INVALID_CALL;
        // A renderer recreated on the same thread is a new candidate.
        static std::atomic<uint32_t> next{1};
        id = HANDLE((uintptr_t(pid)<<32) | next.fetch_add(1));
        if (!SetPropW(w,keys.host,id)) return E_ACCESSDENIED;
        hwnd = w;
        return S_OK;
    }
    uintptr_t command() {
        if (!owns() || GetForegroundWindow()!=hwnd || IsIconic(hwnd)) return 0;
        const auto now = GetTickCount64();
        // A recycled HWND can pass IsWindow indefinitely after the desktop
        // restarts. Rediscover the class even when the cached handle is valid.
        if (now >= scanAfter) {
            scanAfter = now+250;
            controller = FindWindowW(L"LumaTape.Control",nullptr);
        }
        if (!controller) return 0;
        const auto before = uintptr_t(GetPropW(controller,keys.command));
        if (!before || GetPropW(controller,keys.target)!=hwnd) return 0;
        const auto after = uintptr_t(GetPropW(controller,keys.command));
        return liveCommand(before,after,DWORD(GetTickCount64())) ? after : 0;
    }
    void rendered(IDXGISwapChain* chain, uintptr_t ticket, HRESULT hr) {
        if (hr==S_OK) {
            pending=ticket;
            pendingChain=uintptr_t(chain);
        } else if (FAILED(hr) && DWORD(command())==DWORD(ticket)) {
            BOOL exclusive = TRUE;
            bool fallback = hr==DXGI_ERROR_UNSUPPORTED &&
                            chain->GetFullscreenState(&exclusive,nullptr)==S_OK && !exclusive;
            publish(ticket, fallback ? 8u : 4u);
        }
    }
    void presented(IDXGISwapChain* chain, HRESULT result) {
        if (!pending) return;
        auto ticket = pending;
        cancel();
        if (!owns()) return;
        BOOL exclusive = FALSE;
        if (result!=S_OK || !chain || uintptr_t(chain)!=pendingChain ||
            chain->GetFullscreenState(&exclusive,nullptr)!=S_OK ||
            DWORD(command())!=DWORD(ticket)) {
            RemovePropW(hwnd,keys.result);
            return;
        }
        publish(ticket,exclusive ? keys.exclusive : keys.windowed);
    }
};
}
