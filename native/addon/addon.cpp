// Public ReShade SDK events. The runtime owns presentation and module loading.
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <reshade.hpp>
#include "direct_host.h"
#include "lumatape_d3d9.h"
#include "lumatape_d3d11.h"
#include "opengl.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>

static_assert(RESHADE_API_VERSION == 21 && sizeof(void*) == 8);
namespace {
using namespace reshade;
using api::swapchain;
using api::device_api;

struct Session {
    explicit Session(device_api api) : kind(api), host(api==device_api::opengl ? lt::opengl :
        api==device_api::d3d9 ? lt::d3d9 : lt::d3d11) {}
    const device_api kind;
    lt::Host host;
    std::mutex guard;
    std::atomic<bool> retired{false};
    std::unique_ptr<LT9Effect, decltype(&LT9Destroy)> nine{nullptr,LT9Destroy};
    std::unique_ptr<LT11Effect, decltype(&LT11Destroy)> eleven{nullptr,LT11Destroy};
    lt::GLSignal gl;
    DWORD renderThread = 0;
    uintptr_t pending = 0;
    uint64_t native = 0;
    HWND window = nullptr;
    bool fullscreen = false;
    bool disabled = false;

    bool valid() const {
        return !retired.load() && IsWindowVisible(window) && !IsIconic(window) &&
               window == GetForegroundWindow();
    }
    static bool active(void *arg) {
        auto &s=*static_cast<Session*>(arg);
        return s.valid() && s.pending && DWORD(s.host.command())==DWORD(s.pending);
    }

    HRESULT render9(swapchain *chain, float seconds) {
        auto *sc=reinterpret_cast<IDirect3DSwapChain9*>(native);
        auto *dev=reinterpret_cast<IDirect3DDevice9*>(chain->get_device()->get_native());
        D3DPRESENT_PARAMETERS pp{};
        if (!dev || FAILED(sc->GetPresentParameters(&pp)) || pp.hDeviceWindow!=window)
            return S_FALSE;
        fullscreen=!pp.Windowed;
        if (pp.Flags & (D3DPRESENTFLAG_RESTRICTED_CONTENT|D3DPRESENTFLAG_RESTRICT_SHARED_RESOURCE_DRIVER))
            return E_ACCESSDENIED;
        if (!nine) {
            LT9Effect *fx=nullptr;
            auto hr=LT9Create(dev,&fx);
            if (FAILED(hr)) return hr;
            nine.reset(fx);
        }
        // The ReShade D3D9 present event runs inside an active scene.
        return lt::render9Command(nine.get(),sc,unsigned(pending & lt::commandMask),seconds,active,this);
    }

    HRESULT render11(swapchain *chain, float seconds) {
        auto *sc=reinterpret_cast<IDXGISwapChain*>(native);
        auto *dev=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
        DXGI_SWAP_CHAIN_DESC desc{};
        BOOL full=FALSE;
        if (!dev || FAILED(sc->GetDesc(&desc)) || desc.OutputWindow!=window ||
            sc->GetFullscreenState(&full,nullptr)!=S_OK) return S_FALSE;
        fullscreen=full!=FALSE;
        if (desc.Flags & (DXGI_SWAP_CHAIN_FLAG_HW_PROTECTED|DXGI_SWAP_CHAIN_FLAG_RESTRICTED_CONTENT|
                          DXGI_SWAP_CHAIN_FLAG_DISPLAY_ONLY)) return E_ACCESSDENIED;
        LT11Color color;
        switch (chain->get_color_space()) {
        case api::color_space::srgb: color=LT11_SDR; break;
        case api::color_space::scrgb: color=LT11_SCRGB; break;
        case api::color_space::hdr10_pq: color=LT11_HDR10; break;
        default: return DXGI_ERROR_UNSUPPORTED;
        }
        if (!eleven) {
            LT11Effect *fx=nullptr;
            auto hr=LT11Create(dev,&fx);
            if (FAILED(hr)) return hr;
            eleven.reset(fx);
        }
        return lt::render11Command(eleven.get(),sc,unsigned(pending & lt::commandMask),seconds,color,active,this);
    }

    void draw(swapchain *chain, bool partial) {
        pending=0;
        if (retired.load() || !window || chain->get_hwnd()!=window || native!=chain->get_native() ||
            !valid() || FAILED(host.attach(window))) return;
        pending=host.command();
        if (!pending) return; // No shader compilation or GPU resources without LumaTape.
        const auto thread=GetCurrentThreadId();
        if (renderThread!=thread) {
            nine.reset();
            eleven.reset();
            renderThread=thread;
        }
        const float seconds=float(GetTickCount64()%86400000)/1000.f;
        const HRESULT hr=disabled || partial ? DXGI_ERROR_UNSUPPORTED :
            kind==device_api::opengl ? gl.draw(window,unsigned(pending & lt::commandMask),seconds,active,this) :
            kind==device_api::d3d9 ? render9(chain,seconds) : render11(chain,seconds);
        if (FAILED(hr)) {
            // Recover on reset/resize. Never ask Windows to capture the game.
            if (!partial) disabled=true;
            if (!retired.load()) host.acknowledge(pending,false,true);
        }
        if (hr!=S_OK) pending=0;
    }

    void finish(swapchain *chain) {
        if (!pending || renderThread!=GetCurrentThreadId()) return;
        const auto ticket=pending;
        pending=0;
        if (!valid() || native!=chain->get_native() || chain->get_hwnd()!=window) return;
        // finish_present is not an HRESULT. Do not report a lost device,
        // a minimized window or a stale command as a processed frame.
        if (kind==device_api::d3d9) {
            auto *dev=reinterpret_cast<IDirect3DDevice9*>(chain->get_device()->get_native());
            if (!dev || dev->TestCooperativeLevel()!=D3D_OK) return;
        } else if (kind==device_api::opengl) {
            if (!gl.current(window)) return;
        } else {
            auto *dev=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
            if (!dev || dev->GetDeviceRemovedReason()!=S_OK) return;
        }
        if (valid()) host.acknowledge(ticket,fullscreen);
    }
};

// A completion event may race a swap chain reset. Never hold the registry
// lock while asking Direct3D for anything or releasing a COM object.
struct Registry {
    std::mutex lock;
    std::unordered_map<swapchain*,std::shared_ptr<Session>> sessions;
};
Registry *registry=nullptr; // allocated and released only by the SDK lifecycle
std::shared_ptr<Session> lookup(swapchain *sc) {
    std::lock_guard lock(registry->lock);
    auto it=registry->sessions.find(sc);
    return it==registry->sessions.end() ? nullptr : it->second;
}
void destroy(swapchain *sc, bool) noexcept {
    std::shared_ptr<Session> old;
    {
        std::lock_guard lock(registry->lock);
        auto it=registry->sessions.find(sc);
        if (it==registry->sessions.end()) return;
        old=std::move(it->second);
        old->retired=true;
        registry->sessions.erase(it);
    }
}
void init(swapchain *sc, bool) noexcept {
    try {
        destroy(sc,false);
        auto api=sc->get_device()->get_api();
        if (api!=device_api::d3d9 && api!=device_api::d3d11 && api!=device_api::opengl) return;
        auto w=static_cast<HWND>(sc->get_hwnd());
        if (!w || !sc->get_native()) return;
        auto s=std::make_shared<Session>(api);
        s->window=w;
        s->native=sc->get_native();
        std::lock_guard lock(registry->lock);
        registry->sessions.emplace(sc,s);
    } catch (...) { /* Leave the application unmodified on allocation failure. */ }
}
void present(api::command_queue*, swapchain *sc, const api::rect *src, const api::rect *dst,
             uint32_t count, const api::rect *) noexcept {
    if (auto s=lookup(sc)) {
        std::unique_lock lock(s->guard,std::try_to_lock);
        if (lock) s->draw(sc,src || dst || count);
    }
}
void finished(api::command_queue*, swapchain *sc) noexcept {
    if (auto s=lookup(sc)) {
        std::unique_lock lock(s->guard,std::try_to_lock);
        if (lock) s->finish(sc);
    }
}
} // namespace

extern "C" {
__declspec(dllexport) const char *NAME="LumaTape";
__declspec(dllexport) const char *DESCRIPTION="LumaTape for OpenGL and Direct3D 9/11. Controlled by the LumaTape desktop app.";
__declspec(dllexport) bool AddonInit(HMODULE addon, HMODULE runtime) {
    if (!addon || !runtime || registry || !reshade::register_addon(addon,runtime)) return false;
    registry=new(std::nothrow) Registry;
    if (!registry) { reshade::unregister_addon(addon,runtime); return false; }
    reshade::register_event<reshade::addon_event::init_swapchain>(init);
    reshade::register_event<reshade::addon_event::destroy_swapchain>(destroy);
    reshade::register_event<reshade::addon_event::present>(present);
    reshade::register_event<reshade::addon_event::finish_present>(finished);
    return true;
}
__declspec(dllexport) void AddonUninit(HMODULE addon, HMODULE runtime) {
    if (!registry) return;
    reshade::unregister_addon(addon,runtime);
    delete registry;
    registry=nullptr;
}
}
