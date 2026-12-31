#pragma once
#include <windows.h>
#include <memory>

namespace lt {
// A swapchain stays alive across some WGL context changes. Only the owning
// context can use or release its VAO and framebuffer object names.
class GLSignal {
    struct Resources;
    std::unique_ptr<Resources> resources;
public:
    GLSignal() noexcept;
    ~GLSignal();
    bool current(HWND window) const noexcept;
    HRESULT draw(HWND window, unsigned flags, float seconds,
                 bool (*active)(void *), void *user) noexcept;
};
}
