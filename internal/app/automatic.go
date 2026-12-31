package app

import (
	"errors"
	"strconv"
	"strings"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/locale"
)

// Automatic capture is a foreground-following desktop policy. All state is
// owned by the render thread, including the switch commit and the Off barrier.
const autoSettle = 300 * time.Millisecond

var errAutomaticNoFrames = errors.New(locale.Text("Windows не передаёт кадры этого окна. Вернитесь в игру. Если эффект не появился, выберите в игре режим без рамки.", "Windows is not providing frames for this window. Return to the game. If the effect stays off, try borderless mode."))

type automaticSource struct {
	handle  uintptr
	pid     uint32
	created uint64
	bounds  geometry.Rect
	direct  bool
}

type automaticWindow struct {
	paused        bool // ordinary Off: stay off until an explicit On or a new process
	sourceFailed  bool // a rendering failure is scoped to the current source
	foreground    uintptr
	since         time.Time
	recheck       time.Time
	candidate     automaticSource
	attempted     bool
	retries       int
	denied        automaticSource // non-transient preflight rejection, independent of geometry
	recoverable   bool
	lostFocus     bool
	failedSize    geometry.Size
	streamRetries int
	retryFrameAt  time.Time
	healthySince  time.Time
}

func (a *automaticWindow) reset() {
	// Reset only the current observation. A menu or another transient HWND
	// must not clear a permanent denial or the failed source's recovery gate.
	a.foreground, a.candidate = 0, automaticSource{}
	a.since, a.recheck = time.Time{}, time.Time{}
	a.attempted, a.retries = false, 0
}

// The capture ABI v1 carries native HRESULTs as signed decimal suffixes.
// Only retry recognized capture failures after clean teardown. Never match
// localized driver text, joined cleanup errors or arbitrary stage failures.
func temporaryCaptureFailure(err error) bool {
	if err == nil {
		return false
	}
	for cause := errors.Unwrap(err); cause != nil; cause = errors.Unwrap(err) {
		err = cause
	}
	if _, joined := err.(interface{ Unwrap() []error }); joined {
		return false
	}
	if err == errAutomaticNoFrames {
		return true
	}
	msg := err.Error()
	stage, detail, ok := strings.Cut(msg, ": ")
	if !ok || (stage != "capture open" && stage != "capture frame") {
		return false
	}
	switch detail {
	case "Capture source has an empty size", "The selected game has no visible client area",
		"Cannot determine source display color mode: no visible monitor",
		"Cannot determine source display color mode: no matching active output",
		"The captured game window has closed",
		"Cannot align captured content with the game client area; use borderless mode or Lightweight":
		return true
	}
	_, suffix, ok := strings.Cut(detail, " (HRESULT ")
	if !ok || !strings.HasSuffix(suffix, ")") {
		return false
	}
	code, err := strconv.ParseInt(strings.TrimSuffix(suffix, ")"), 10, 32)
	if err != nil {
		return false
	}
	switch uint32(code) {
	case 0x887a0005, 0x887a0007, 0x887a0022, 0x887a0026, 0x887a0027: // DXGI removed, reset, unavailable, access lost, timeout
		return true
	}
	return false
}

// Preflight failures and a stream that opens but delivers no frames have
// separate budgets. Successfully opening WGC is not proof of recovery.
func (a *automaticWindow) openFailed(err error, now time.Time) bool {
	if !temporaryCaptureFailure(err) {
		a.denied = a.candidate
		return false
	}
	if a.retries >= 2 {
		return false
	}
	a.recheck = now.Add(time.Second << a.retries)
	a.retries++
	a.attempted = false
	return true
}

func (a *automaticWindow) frameFailed(canSwitch bool, err error, gate captureRecoveryGate) {
	a.reset()
	a.retryFrameAt, a.healthySince = time.Time{}, time.Time{}
	a.sourceFailed = canSwitch
	a.recoverable = canSwitch && !gate.blocked && temporaryCaptureFailure(err)
	a.failedSize, a.lostFocus = gate.sourceSize, false
}

// A DirectX game can change its swap chain while loading, without changing
// HWND, focus or geometry. Reopen after clean teardown, at most twice. The
// ordinary candidate checks still have to pass before a retry can commit.
func (a *automaticWindow) scheduleFrameRetry(now time.Time) bool {
	if !a.recoverable || !a.sourceFailed || a.paused || a.streamRetries >= 2 || !a.retryFrameAt.IsZero() {
		return false
	}
	a.retryFrameAt = now.Add(time.Second << a.streamRetries)
	a.streamRetries++
	return true
}

func (a *automaticWindow) frameRetryDue(now time.Time) bool {
	return a.sourceFailed && a.recoverable && !a.paused && !a.retryFrameAt.IsZero() && !now.Before(a.retryFrameAt)
}

// A single frame followed by another device failure must not create an
// endless restart loop. Count only uninterrupted successful presentation.
func (a *automaticWindow) presented(now time.Time) {
	if a.streamRetries == 0 {
		return
	}
	if a.healthySince.IsZero() || now.Before(a.healthySince) {
		a.healthySince = now
	} else if now.Sub(a.healthySince) >= captureRelapseWindow {
		a.streamRetries = 0
		a.healthySince = time.Time{}
	}
}

func (a *automaticWindow) canRetryFrame(source automaticSource) bool {
	return a.sourceFailed && a.recoverable && (a.lostFocus || source.direct ||
		(a.failedSize.W > 0 && a.failedSize.H > 0 && source.bounds.Size() != a.failedSize))
}

func (a *automaticWindow) observe(source automaticSource, now time.Time) bool {
	if source.handle == 0 || source.pid == 0 || source.created == 0 || source.bounds.W <= 0 || source.bounds.H <= 0 {
		a.reset()
		return false
	}
	if source.handle == a.denied.handle && source.pid == a.denied.pid && source.created == a.denied.created {
		a.attempted = true
		return false
	}
	if a.candidate != source || now.Before(a.since) {
		a.candidate, a.since, a.attempted, a.retries = source, now, false, 0
		return false
	}
	if a.attempted || now.Before(a.recheck) || now.Sub(a.since) < autoSettle {
		return false
	}
	a.attempted = true
	return true
}

func (a *automaticWindow) committed(previous, next config.Config) {
	a.committedSource(previous, next, false)
}

func (a *automaticWindow) committedSource(previous, next config.Config, retrySame bool) {
	retries := a.streamRetries
	*a = automaticWindow{paused: a.paused}
	if retrySame && next.AutoWindow && next.Enabled {
		a.streamRetries = retries
	}
	switch {
	case previous.AutoWindow != next.AutoWindow || next.Enabled:
		a.paused = false
	case previous.Enabled:
		a.paused = true
	}
}

func (a *automaticWindow) allowed(c config.Config, controlled, suspended, recovery bool) bool {
	return controlled && c.AutoWindow && !a.paused && (!suspended || a.sourceFailed) && !recovery && !c.Aspect.Enabled &&
		!(c.Target.Kind == "monitor" && c.Enabled)
}

// An explicit UI choice can pin any window. A queued preference edit built
// for a previous automatic window cannot redirect the follower, even if both
// windows have the same title (in which case config equality cannot tell).
func staleAutomaticSource(previous, next config.Config, selectedChanged bool) bool {
	return previous.AutoWindow && next.AutoWindow && selectedChanged
}

// A live automatic window belongs to the session. A tab/document title
// observed while switching focus must not turn into a saved source selector,
// even when Off or an emergency persists other settings. Keep the requested
// shader/transfer and the Full window target kind valid without an HWND.
func withoutAutomaticTarget(c config.Config) config.Config {
	c.Target.WindowTitle = ""
	c.Enabled, c.Aspect.Enabled = false, false
	return c
}

func desktopStartup(c config.Config, controlled bool) config.Config {
	if controlled && c.AutoWindow {
		c.Target = config.Target{Kind: "window"}
		// Only window capture can project the system cursor. Direct mode
		// keeps its shape and never starts the projection worker.
		if c.Capture.Transfer != config.TransferDirect && c.Screen.Shape == config.ShapeConvex {
			c.Screen.Shape = config.ShapeRounded
		}
		return withoutAutomaticTarget(c)
	}
	return c
}

func automaticDraft(current config.Config, title string) config.Config {
	next := current
	next.Target = config.Target{Kind: "window", WindowTitle: title}
	next.Enabled = true
	if next.Mode == "overlay" && next.Capture.Transfer == config.TransferAuto && next.Capture.AllowWindowCapture {
		next.Mode = "full"
	}
	return next
}
