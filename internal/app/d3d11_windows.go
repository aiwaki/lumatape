//go:build windows

package app

import (
	"syscall"
	"time"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

var (
	dxUser       = syscall.NewLazyDLL("user32.dll")
	dxReadProp   = dxUser.NewProc("GetPropW")
	dxWriteProp  = dxUser.NewProc("SetPropW")
	dxRemoveProp = dxUser.NewProc("RemovePropW")
	dxClock      = syscall.NewLazyDLL("kernel32.dll").NewProc("GetTickCount64")
	dx9Keys      = makeDirectKeys("D3D9")
	dx11Keys     = makeDirectKeys("D3D11")
	dx12Keys     = makeDirectKeys("D3D12")
	vulkanKeys   = makeDirectKeys("Vulkan")
	openGLKeys   = makeDirectKeys("OpenGL")
)

func makeDirectKeys(api string) *directKeys {
	key := func(part string) *uint16 { return win32.U16("LumaTape." + api + "." + part + ".v2") }
	return &directKeys{api, key("Host"), key("Command"), key("Target"), key("Result")}
}

func dxProperty(w uintptr, key *uint16) uintptr {
	if w == 0 {
		return 0
	}
	v, _, _ := dxReadProp.Call(w, uintptr(unsafe.Pointer(key)))
	return v
}
func directHost(hwnd uintptr) directEndpoint {
	for _, keys := range []*directKeys{dx11Keys, dx12Keys, dx9Keys, vulkanKeys, openGLKeys} {
		if v := dxProperty(hwnd, keys.host); v != 0 && win32.SameProcess(hwnd, uint32(v>>32)) {
			return directEndpoint{keys: keys, host: v, target: hwnd}
		}
	}
	return directEndpoint{}
}

func (a *application) stopDirect() {
	if a.direct.ticket == 0 {
		return
	}
	dxRemoveProp.Call(a.tray.HWND, uintptr(unsafe.Pointer(a.direct.keys.command)))
	dxRemoveProp.Call(a.tray.HWND, uintptr(unsafe.Pointer(a.direct.keys.target)))
	a.direct.clearCommand()
}

func (a *application) directResult() string {
	d := a.direct
	if d.ticket == 0 || d.target != a.target.Handle || win32.Foreground() != d.target || !win32.SameProcess(d.target, a.target.PID) || d.keys == nil || dxProperty(d.target, d.keys.host) != d.host {
		return ""
	}
	ack := dxProperty(d.target, d.keys.result)
	now, _, _ := dxClock.Call()
	result := d.keys.feedback(d.ticket, uint64(ack), uint32(now))
	// A replacement swap chain may detach while its result is being read.
	if result != "" && dxProperty(d.target, d.keys.host) != d.host {
		return ""
	}
	if result == "windowed-incompatible" && (a.tray == nil ||
		dxProperty(a.tray.HWND, d.keys.target) != d.target ||
		uint32(dxProperty(a.tray.HWND, d.keys.command)) != d.ticket) {
		return ""
	}
	return result
}

// A rejected endpoint stays dormant until the game publishes a new host or
// the user restarts the effect. Never infer permission for window capture.
func (a *application) rejectDirect(endpoint directEndpoint, reason string) {
	a.direct.rejected = endpoint
	a.stopDirect()
	a.waitForActiveWindow()
	a.record("direct_host_rejected", map[string]any{"api": endpoint.keys.api, "reason": reason})
}

// The game owns presentation. The desktop publishes a renewable command,
// never draws a second image and never waits on the game thread.
func (a *application) frameDirect(flags uint32, endpoint directEndpoint) error {
	if a.visible || a.capture != nil || a.pointerSession != nil {
		a.hide()
		if err := a.closeCapture(); err != nil {
			return err
		}
		if a.pointerFailure != nil {
			return nil
		}
	}
	d := &a.direct
	now, _, _ := dxClock.Call()
	if dxProperty(a.target.Handle, endpoint.keys.host) != endpoint.host || uint32(endpoint.host>>32) != a.target.PID {
		a.stopDirect()
		return nil
	}
	if d.directEndpoint != endpoint || d.ticket&dxOptionsMask != flags {
		a.stopDirect()
		d.directEndpoint = endpoint
		d.generation = dxNextGeneration(d.generation, uint32(now), uint32(dxProperty(a.target.Handle, d.keys.result)))
		d.ticket = d.generation | flags
		if ok, _, err := dxWriteProp.Call(a.tray.HWND, uintptr(unsafe.Pointer(a.direct.keys.target)), d.target); ok == 0 {
			return err
		}
	}
	if ok, _, err := dxWriteProp.Call(a.tray.HWND, uintptr(unsafe.Pointer(a.direct.keys.command)), (now<<32)|uintptr(d.ticket)); ok == 0 {
		return err
	}
	result := a.directResult()
	switch {
	case result == "windowed-incompatible" || result == "error":
		a.rejectDirect(endpoint, result)
	case directPresented(result):
		d.waiting = time.Time{}
		a.setPhase("active", "")
	default:
		if d.waiting.IsZero() {
			d.waiting = time.Now()
		}
		if frameTimedOut(d.waiting, time.Now()) {
			a.rejectDirect(endpoint, "timeout")
			return nil
		}
		a.setPhase("waiting-frame", locale.Text("Ждём кадр от игры", "Waiting for the game to present"))
	}
	return nil
}
