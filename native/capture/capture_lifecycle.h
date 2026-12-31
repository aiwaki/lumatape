#pragma once

#include <stdexcept>

namespace lumatape {

// Entry points are confined to the creating thread, but synchronous Windows
// messages can reenter that very thread while it is closing WGC or drawing.
// After shutdown begins even an unsuccessful Close permits only a Close retry:
// the worker may still be releasing the frame pool, or the device may be gone.
class CaptureLifecycle {
    bool busy = false;
    bool retiring = false;
public:
    constexpr bool accepts(bool closing = false) const noexcept {
        return !busy && (closing || !retiring);
    }

    class Call {
        CaptureLifecycle& owner;
    public:
        constexpr explicit Call(CaptureLifecycle& session, bool closing = false) : owner(session) {
            if (!owner.accepts(closing)) throw std::runtime_error("Capture is busy or closing");
            owner.busy = true;
            owner.retiring = closing;
        }
        Call(const Call&) = delete;
        Call& operator=(const Call&) = delete;
        constexpr ~Call() { owner.busy = false; }
    };
};
} // namespace lumatape
