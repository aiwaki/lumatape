//go:build windows

package capture

import (
	"fmt"
	"path/filepath"
	"syscall"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/platform/win32"
)

type Library struct {
	opened                          bool
	dll                             *syscall.DLL
	open, acquire, release, close   *syscall.Proc
	openEx, stats                   *syscall.Proc
	telemetry, intervalUS           *syscall.Proc
	idleReuse                       *syscall.Proc
	openColor, beginHDR, presentHDR *syscall.Proc
}
type Capture struct {
	library     *Library
	handle      uintptr
	errorBuffer [2048]byte
	transfer    Transfer
	intervalUS  int32
	whiteMilli  uint32
}

func Load(dir string) (*Library, error) {
	dll, e := syscall.LoadDLL(filepath.Join(dir, "lumatape_capture.dll"))
	if e != nil {
		return nil, fmt.Errorf("Full mode needs optional lumatape_capture.dll: %w", e)
	}
	l := &Library{dll: dll}
	ok := false
	defer func() {
		if !ok {
			dll.Release()
		}
	}()
	abi, e := dll.FindProc("vhs_capture_abi_version")
	if e != nil {
		return nil, e
	}
	version, _, _ := abi.Call()
	if version != 1 || unsafe.Sizeof(Frame{}) != 56 || unsafe.Sizeof(Stats{}) != 40 {
		return nil, fmt.Errorf("unsupported capture ABI %d", version)
	}
	for n, out := range map[string]**syscall.Proc{"vhs_capture_open": &l.open, "vhs_capture_acquire": &l.acquire, "vhs_capture_release": &l.release, "vhs_capture_close": &l.close} {
		p, e := dll.FindProc(n)
		if e != nil {
			return nil, e
		}
		*out = p
	}
	// Additive ABI v1 exports. Older bridges still work in their GPU-only mode.
	l.openEx, _ = dll.FindProc("vhs_capture_open_ex")
	l.stats, _ = dll.FindProc("vhs_capture_get_stats")
	l.intervalUS, _ = dll.FindProc("vhs_capture_interval_us")
	l.telemetry, _ = dll.FindProc("vhs_capture_get_telemetry_v1")
	l.idleReuse, _ = dll.FindProc("vhs_capture_can_reuse_idle")
	l.openColor, _ = dll.FindProc("vhs_capture_open_color")
	l.beginHDR, _ = dll.FindProc("vhs_capture_begin_hdr")
	l.presentHDR, _ = dll.FindProc("vhs_capture_present_hdr")
	if l.telemetry != nil && unsafe.Sizeof(TelemetryV1{}) != 136 {
		return nil, fmt.Errorf("unsupported capture telemetry layout")
	}
	ok = true
	return l, nil
}
func (l *Library) SupportsCompatibility() bool {
	return l != nil && l.dll != nil && l.openEx != nil && l.stats != nil
}

func (l *Library) Open(hwnd uintptr, transfer Transfer) (*Capture, error) {
	if !win32.CaptureSourceAllowed(hwnd) {
		return nil, fmt.Errorf("capture source is unavailable or is a Windows/LumaTape helper window; select a game window")
	}
	return l.openAllowed(hwnd, transfer)
}

func (l *Library) openAllowed(hwnd uintptr, transfer Transfer) (*Capture, error) {
	// Proc addresses outlive a call to DLL.Release in Go, but may point
	// into an unmapped module. A closed owner cannot start a new session.
	if l == nil || l.dll == nil {
		return nil, fmt.Errorf("capture library is closed")
	}
	if transfer != TransferGPU && transfer != TransferCompatibility {
		return nil, fmt.Errorf("unknown capture transfer %d", transfer)
	}
	if transfer == TransferCompatibility && !l.SupportsCompatibility() {
		return nil, fmt.Errorf("explicit CPU compatibility requires an updated lumatape_capture.dll with transfer statistics")
	}
	l.opened = true
	c := &Capture{library: l, transfer: transfer}
	var r uintptr
	// Negotiate FP16 only when the bridge can also display it. Old hosts and
	// DLLs must never mistake linear scRGB for an encoded 8-bit texture.
	if l.openColor != nil && l.beginHDR != nil && l.presentHDR != nil {
		r, _, _ = l.openColor.Call(hwnd, uintptr(transfer), uintptr(unsafe.Pointer(&c.whiteMilli)),
			uintptr(unsafe.Pointer(&c.handle)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	} else if transfer == TransferCompatibility {
		r, _, _ = l.openEx.Call(hwnd, uintptr(transfer), uintptr(unsafe.Pointer(&c.handle)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	} else {
		r, _, _ = l.open.Call(hwnd, uintptr(unsafe.Pointer(&c.handle)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	}
	if int32(r) != 1 {
		if c.handle != 0 {
			return c, c.err("capture open; cleanup required")
		}
		return nil, c.err("capture open")
	}
	c.intervalUS = -1
	if l.intervalUS != nil {
		value, _, _ := l.intervalUS.Call(c.handle)
		c.intervalUS = int32(value)
	}
	return c, nil
}

// CaptureIntervalUS is the WGC minimum read back at open, not a measured FPS.
// -1 denotes unsupported/unknown, -2 a failed request, 0 a valid system value.
func (c *Capture) CaptureIntervalUS() int32 { return c.intervalUS }

func (c *Capture) Transfer() Transfer { return c.transfer }

// HDRWhite is the linear scRGB value of Windows SDR white, or 0 for SDR.
func (c *Capture) HDRWhite() float32 {
	if c == nil {
		return 0
	}
	return float32(c.whiteMilli) / 1000
}

func (c *Capture) BeginHDR(overlay uintptr, width, height int) error {
	if c.HDRWhite() == 0 || c.handle == 0 || overlay == 0 || width < 1 || height < 1 {
		return fmt.Errorf("invalid HDR render target")
	}
	r, _, _ := c.library.beginHDR.Call(c.handle, overlay, uintptr(width), uintptr(height),
		uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) != 1 {
		return c.err("HDR draw")
	}
	return nil
}

func (c *Capture) PresentHDR(vsync bool) error {
	if c.HDRWhite() == 0 || c.handle == 0 {
		return fmt.Errorf("no HDR capture to present")
	}
	var sync uintptr
	if vsync {
		sync = 1
	}
	r, _, _ := c.library.presentHDR.Call(c.handle, sync,
		uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) != 1 {
		return c.err("HDR present")
	}
	return nil
}

// CanReuseIdleFrame is deliberately optional. An old bridge cannot positively
// validate an aged repeat, so the host retains its conservative age policy.
// Call while the acquired texture remains owned, before Release.
func (c *Capture) CanReuseIdleFrame() (bool, error) {
	if c.library.idleReuse == nil {
		return false, nil
	}
	r, _, _ := c.library.idleReuse.Call(c.handle, uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) < 0 {
		return false, c.err("capture idle reuse")
	}
	return int32(r) == 1, nil
}

// Telemetry is optional: older bridges, including GPU-only ABI v1, return nil.
// Diagnostic errors are exposed separately so callers can keep rendering.
func (c *Capture) Telemetry() (*TelemetryV1, error) {
	if c.library.telemetry == nil {
		return nil, nil
	}
	s := TelemetryV1{StructSize: 136}
	r, _, _ := c.library.telemetry.Call(c.handle, uintptr(unsafe.Pointer(&s)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) != 1 {
		return nil, c.err("capture telemetry")
	}
	if s.StructSize != 136 || s.Version != 1 {
		return nil, fmt.Errorf("unsupported capture telemetry size=%d version=%d", s.StructSize, s.Version)
	}
	return &s, nil
}

func (c *Capture) Stats() (Stats, error) {
	s := Stats{StructSize: 40, Transfer: c.transfer}
	if c.library.stats == nil {
		return s, nil
	}
	r, _, _ := c.library.stats.Call(c.handle, uintptr(unsafe.Pointer(&s)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) != 1 {
		return Stats{}, c.err("capture transfer statistics")
	}
	if s.Transfer != c.transfer {
		return Stats{}, fmt.Errorf("capture bridge changed transfer path without authorization")
	}
	return s, nil
}
func (c *Capture) err(stage string) error {
	b := c.errorBuffer[:]
	for i, v := range b {
		if v == 0 {
			b = b[:i]
			break
		}
	}
	return fmt.Errorf("%s: %s", stage, string(b))
}
func (c *Capture) Acquire() (Frame, bool, error) {
	f := Frame{StructSize: 56}
	r, _, _ := c.library.acquire.Call(c.handle, uintptr(unsafe.Pointer(&f)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) < 0 {
		return Frame{}, false, c.err("capture frame")
	}
	return acquiredFrame(int32(r), f)
}
func (c *Capture) Release() error {
	r, _, _ := c.library.release.Call(c.handle, uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) < 0 {
		return c.err("release capture texture")
	}
	return nil
}
func (c *Capture) Close() error {
	if c == nil || c.handle == 0 {
		return nil
	}
	r, _, _ := c.library.close.Call(uintptr(unsafe.Pointer(&c.handle)), uintptr(unsafe.Pointer(&c.errorBuffer[0])), uintptr(len(c.errorBuffer)))
	if int32(r) < 0 {
		return c.err("close capture")
	}
	return nil
}
func (l *Library) Close() {
	if l != nil && l.dll != nil {
		// This library is loaded once per engine process. Closing WGC
		// revokes Closed but cannot drain callbacks already dispatched by
		// Windows. Keep their code mapped until process exit, even if an
		// open failed after subscription. Capture.Close owns all sessions.
		if !l.opened {
			l.dll.Release()
		}
		l.dll = nil
	}
}
