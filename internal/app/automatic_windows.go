//go:build windows

package app

import (
	"errors"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

var errAutomaticSourceChanged = errors.New("automatic source changed before commit")

func (a *application) waitForActiveWindow() {
	if a.cfg.Capture.Transfer == config.TransferDirect {
		reason := a.cfg.DirectRestriction()
		if reason == "" {
			reason = locale.Text("Открой игру с модулем LumaTape.", "Open a game with the LumaTape module.")
		}
		a.setPhase("waiting-source", reason)
		return
	}
	a.setPhase("waiting-source", locale.Text("Ожидается активное окно", "Waiting for an active window"))
}

func (a *application) profileForDisk() config.Config {
	if a.controllerPID != 0 && a.cfg.AutoWindow {
		return withoutAutomaticTarget(a.cfg)
	}
	return a.cfg
}

func (a *application) geometryPending() bool {
	return a.windowRestore != nil || a.windowRecoveryError != nil || a.displaySession != nil || a.displayTerminalSeen || !a.confirmationDeadline.IsZero()
}

func (a *application) canFollowForeground() bool {
	return a.automatic.allowed(a.cfg, a.controllerPID != 0, a.suspended, a.geometryPending()) &&
		!a.quit && a.pointerFailure == nil && a.tray != nil && a.tray.HotkeysRegistered()
}

// Resume never resolves a title or chooses the current focus synchronously.
// The same source checks and stabilization as on launch still apply.
func (a *application) canResumeAutomatic() bool {
	return !a.quit && a.controllerPID != 0 && a.cfg.AutoWindow && !a.cfg.Enabled && !a.cfg.Aspect.Enabled &&
		!a.geometryPending() && !win32.SameProcess(a.target.Handle, a.target.PID) &&
		a.tray != nil && a.tray.HotkeysRegistered() && a.pointerFailure == nil && a.phase != "error" &&
		a.phase != "recovery-error" && !a.tray.PendingAction() && (a.control == nil || !a.control.PendingStop())
}

func (a *application) automaticCandidate(hwnd uintptr) (win32.Window, automaticSource) {
	direct := a.cfg.Capture.Transfer == config.TransferDirect
	// A game can register its host long after it obtains focus. Do not select
	// a regular foreground window or open capture while waiting for it.
	if direct && (!a.direct.available(directHost(hwnd)) || dxOptions(automaticDraft(a.cfg, "")) == 0) {
		return win32.Window{}, automaticSource{}
	}
	w, created, ok := win32.AutomaticWindow(hwnd, a.controllerPID)
	if ok {
		bounds, err := win32.ClientBounds(hwnd)
		moving, motionErr := win32.InMoveSize(hwnd)
		if err == nil && motionErr == nil && !moving && bounds.W > 0 && bounds.H > 0 {
			return w, automaticSource{handle: hwnd, pid: w.PID, created: created, bounds: bounds, direct: direct}
		}
	}
	return win32.Window{}, automaticSource{}
}

// WGC preflight can block. An Off/exit request, a different foreground HWND,
// PID reuse or a move during that interval must discard the uncommitted frame.
func (a *application) automaticStillCurrent(source automaticSource) bool {
	if !a.canFollowForeground() || a.topologyPaused {
		return false
	}
	_, now := a.automaticCandidate(source.handle)
	return now == source && source.handle != 0 && !a.tray.PendingAction() && (a.control == nil || !a.control.PendingStop())
}

func (a *application) followForeground(now time.Time) {
	g := &a.automatic
	if !a.canFollowForeground() || a.topologyPaused {
		g.reset()
		return
	}
	// observeForegroundSource sampled this HWND during the same event pump.
	// The fast path must not query process metadata at the render frequency.
	hwnd := a.lastForeground
	same := a.cfg.Enabled && hwnd == a.target.Handle
	if hwnd != 0 && !same && g.sourceFailed && g.recoverable {
		g.lostFocus = true
	}
	if hwnd == 0 || (same && (!g.sourceFailed || !g.recoverable || a.captureRecovery.blocked)) {
		if g.foreground != 0 {
			g.reset()
		}
		return
	}
	if hwnd != g.foreground {
		g.reset()
		g.foreground = hwnd
	}
	if now.Before(g.recheck) {
		return
	}
	w, source := a.automaticCandidate(hwnd)
	if same && source.handle != 0 && !g.canRetryFrame(source) && !g.frameRetryDue(now) {
		g.reset()
		g.foreground, g.recheck = hwnd, now.Add(500*time.Millisecond)
		return
	}
	if !g.observe(source, now) {
		// Avoid process/enumeration work in a hot loop. Foreground changes
		// and closing a transient service window bypass the delayed retry.
		if source.handle == 0 || g.attempted {
			g.foreground, g.recheck = hwnd, now.Add(time.Second)
			if source.handle == 0 && a.cfg.Capture.Transfer == config.TransferDirect {
				g.recheck = now.Add(150 * time.Millisecond)
			}
		} else {
			g.recheck = now.Add(75 * time.Millisecond)
		}
		return
	}
	if a.tray.PendingAction() || (a.control != nil && a.control.PendingStop()) {
		g.reset()
		return
	}
	stableSince := g.since
	next := automaticDraft(a.cfg, w.Title)
	err := a.applyWithOrigin(next, false, false, []win32.Window{w}, false, win32.Window{}, source)
	if errors.Is(err, errAutomaticSourceChanged) {
		g.reset()
		return
	}
	if err != nil {
		if !a.quit && g.openFailed(err, time.Now()) {
			a.record("automatic_window_retry", map[string]any{"attempt": g.retries})
			return
		}
		if same && !g.retryFrameAt.IsZero() {
			g.retryFrameAt = time.Time{}
			a.setPhase("error", err.Error())
		}
		a.issue(locale.Text("Не удалось включить эффект для окна", "Could not enable the effect for this window"), err.Error())
		return
	}
	a.sourceMotion = sourceMotionGate{target: hwnd, bounds: source.bounds, stableSince: stableSince, observed: true}
	a.record("automatic_window_selected", map[string]any{"width": source.bounds.W, "height": source.bounds.H})
}
