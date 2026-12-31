#pragma once

#include <windows.h>
#include <process.h>
#include <winrt/base.h>

#include <stdexcept>

// GraphicsCaptureSession.Close may synchronously wait for a compositor RPC.
// The WGL thread owns windows and must still service synchronous Win32 sends.
// Never pump posted commands (or enter another render) inside teardown.
namespace lumatape {
class CaptureStop {
    winrt::handle thread;
    bool delayed = false;
public:
    using Task = unsigned (__stdcall *)(void*);
    void run(Task task, void* owner, DWORD timeout_ms = 1500) {
        if (!thread) {
            thread.attach(reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, task, owner, 0, nullptr)));
            if (!thread) throw std::runtime_error("Cannot start Windows capture shutdown");
        }
        auto handle = thread.get();
        const auto end = GetTickCount64() + (delayed ? 0 : timeout_ms);
        for (;;) {
            auto now = GetTickCount64();
            auto wait = MsgWaitForMultipleObjectsEx(1, &handle,
                now < end ? static_cast<DWORD>(end - now) : 0, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
            if (wait == WAIT_OBJECT_0) {
                thread.close();
                delayed = false;
                return;
            }
            if (wait == WAIT_OBJECT_0 + 1 && now < end) {
                MSG message{};
                PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
                continue;
            }
            // Keep the worker, DLL and its owner alive. A retry just polls
            // this same thread. The engine treats unfinished cleanup as fatal.
            delayed = true;
            throw std::runtime_error("Windows capture shutdown timed out");
        }
    }
    bool pending() const noexcept { return !!thread; }
};
} // namespace lumatape
