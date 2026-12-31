//go:build windows

package app

import (
	"errors"
	"fmt"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/capture"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func (a *application) findTarget(next config.Config, selected []win32.Window) (win32.Window, error) {
	if next.Target.Kind != "window" {
		if next.Target.Monitor >= len(a.monitors) {
			return win32.Window{}, fmt.Errorf(locale.Text("выбранный монитор отсутствует", "the selected monitor is unavailable"))
		}
		return win32.Window{}, nil
	}
	if len(selected) > 0 {
		w := selected[0]
		if w.PID == a.controllerPID && a.controllerPID != 0 {
			return win32.Window{}, fmt.Errorf(locale.Text("окно управления LumaTape нельзя выбрать источником", "LumaTape controller cannot be selected as a source"))
		}
		if w.Handle == 0 || !win32.SameProcess(w.Handle, w.PID) {
			return win32.Window{}, fmt.Errorf(locale.Text("выбранное окно закрыто", "the selected window has closed"))
		}
		if !win32.CaptureSourceAllowed(w.Handle) {
			return win32.Window{}, fmt.Errorf(locale.Text("служебное окно Windows или LumaTape нельзя выбрать источником; выберите окно игры", "a Windows or LumaTape helper window cannot be a capture source; select a game window"))
		}
		return w, nil
	}
	if a.cfg.Target == next.Target && win32.SameProcess(a.target.Handle, a.target.PID) && win32.CaptureSourceAllowed(a.target.Handle) {
		return a.target, nil
	}
	var target win32.Window
	for _, w := range a.availableWindows() {
		if w.Title != next.Target.WindowTitle {
			continue
		}
		if target.Handle != 0 {
			return win32.Window{}, fmt.Errorf(locale.Text("заголовок совпал с несколькими окнами; выберите конкретное окно", "the title matches multiple windows; select a specific window"))
		}
		target = w
	}
	if target.Handle == 0 {
		return target, fmt.Errorf(locale.Text("окно источника не найдено; выберите открытое окно", "source window not found; select an open window"))
	}
	return target, nil
}

func (a *application) setCaptureCapability(transfer string, err error) {
	c := CapabilityStatus{State: "available"}
	if err != nil {
		c.State, c.Reason = "failed", err.Error()
		var backend *BackendUnavailableError
		if errors.As(err, &backend) {
			c.Code, c.Reason = backend.Code, backend.Message
			if errors.Is(backend.Cause, capture.ErrGPUInteropUnavailable) {
				c.State = "unavailable"
			}
		}
	}
	if transfer == config.TransferCompatibility {
		a.cpuCapability = c
	} else {
		a.gpuCapability = c
	}
}

func (a *application) loadCaptureBridge() {
	if a.library == nil && a.captureError == nil && a.directory != "" {
		a.library, a.captureError = capture.Load(a.directory)
		a.probeGPUCapability()
	}
}

func (a *application) probeGPUCapability() {
	if a.library == nil {
		return
	}
	err := capture.ProbeGPUInterop(a.api.GLProc)
	a.gpuCapability = initialGPUCapability(err, a.library.SupportsCompatibility())
	detail := "prerequisites present; live capture not tested"
	if err != nil {
		detail = err.Error()
	}
	a.record("gpu_prerequisites", map[string]any{"capability": a.gpuCapability, "detail": detail})
}

func (a *application) capturePreflight(next config.Config) error {
	if next.Mode != "full" || next.Capture.Transfer == config.TransferDirect {
		return nil
	}
	if !windowCaptureAllowed(next, a.controllerPID != 0) {
		return captureConsentError()
	}
	a.loadCaptureBridge()
	if next.Capture.Transfer == config.TransferGPU && a.gpuCapability.State == "unavailable" {
		return gpuUnavailable(capture.ErrGPUInteropUnavailable, a.library.SupportsCompatibility())
	}
	return nil
}

// Validate DLL support even when a minimized source prevents opening WGC.
// Merely saving preferences or disabling an effect doesn't require the DLL.
func (a *application) captureBridgeReady(next config.Config) error {
	if !windowCaptureAllowed(next, a.controllerPID != 0) {
		return captureConsentError()
	}
	if err := a.capturePreflight(next); err != nil {
		return err
	}
	if a.library == nil {
		return fmt.Errorf(locale.Text("Full недоступен: %v", "Full is unavailable: %v"), a.captureError)
	}
	cpu := next.Capture.Transfer == config.TransferCompatibility || (next.Capture.Transfer == config.TransferAuto &&
		a.gpuCapability.State == "unavailable" && a.gpuCapability.Code == "gpu_interop_unavailable")
	if cpu && !a.library.SupportsCompatibility() {
		return errors.New(locale.Text("Full CPU требует обновлённую capture DLL", "Full CPU requires an updated capture DLL"))
	}
	return nil
}

func (a *application) openCandidate(next config.Config, target win32.Window) (*capture.Capture, error) {
	if err := a.captureBridgeReady(next); err != nil {
		return nil, err
	}
	if !win32.SameProcess(target.Handle, target.PID) {
		return nil, fmt.Errorf(locale.Text("окно источника закрыто или изменилось; выберите открытое окно", "the source window has closed or changed; select an open window"))
	}
	preference := next.Capture.Transfer
	transfer := preference
	if transfer == config.TransferAuto {
		transfer = config.TransferGPU
	}
	if preference == config.TransferAuto && a.gpuCapability.State == "unavailable" && a.gpuCapability.Code == "gpu_interop_unavailable" {
		transfer = config.TransferCompatibility
	}
	open := func(kind string) (*capture.Capture, error) {
		if kind == config.TransferCompatibility && !a.library.SupportsCompatibility() {
			return nil, fmt.Errorf(locale.Text("Full CPU требует обновлённую capture DLL", "Full CPU requires an updated capture DLL"))
		}
		c := next
		c.Capture.Transfer = kind
		candidate, err := a.library.Open(target.Handle, captureTransfer(c))
		if err != nil && candidate != nil {
			if cleanup := candidate.Close(); cleanup != nil {
				a.failTerminal(cleanup, true)
				err = errors.Join(err, cleanup)
			}
			candidate = nil
		}
		if kind == config.TransferGPU && !a.quit && isMissingGPUInterop(err) {
			a.record("gpu_open_rejected", map[string]any{"detail": err.Error()})
			err = gpuUnavailable(err, a.library.SupportsCompatibility())
		} else if err != nil && !a.quit {
			err = displayFailure(err)
			var backend *BackendUnavailableError
			if errors.As(err, &backend) {
				a.record("capture_color_rejected", map[string]any{"code": backend.Code, "detail": backend.Cause.Error()})
			}
		}
		a.setCaptureCapability(kind, err)
		return candidate, err
	}
	candidate, err := open(transfer)
	if !a.quit && shouldFallbackCapture(preference, transfer, err) {
		a.record("capture_auto_fallback", map[string]any{"reason": err.Error(), "from": "gpu", "to": "compatibility"})
		candidate, err = open(config.TransferCompatibility)
	}
	return candidate, err
}

// ApplyDraft is the only interactive preference commit path. Full preflight
// happens before replacing a working backend. A failed request is never
// silently turned into Lightweight; only an Auto preference permits CPU fallback.
func (a *application) ApplyDraft(next config.Config, selected ...win32.Window) error {
	return a.applyPreferences(next, true, true, selected, false)
}

func (a *application) toggleDraft() (config.Config, error) {
	live := win32.SameProcess(a.target.Handle, a.target.PID) && win32.CaptureSourceAllowed(a.target.Handle)
	return toggleDraft(a.cfg, a.suspended, a.controllerPID != 0, live)
}

func (a *application) disableFilter() error {
	// Repeating an explicit off must not retry a suspended capture or replay
	// another setting. An existing unsaved warning remains authoritative.
	if !a.cfg.Enabled {
		a.automatic.paused = a.cfg.AutoWindow
		a.automatic.reset()
		if a.ownsFullscreen() {
			return a.setFullscreenWindow(false)
		}
		return nil
	}
	next := a.cfg
	next.Enabled = false
	return a.ApplyDraft(next)
}

func (a *application) applyPreferences(next config.Config, explicitGeometry, persist bool, selected []win32.Window, reapplyWindow bool) error {
	return a.applyWithOrigin(next, explicitGeometry, persist, selected, reapplyWindow, win32.Window{}, automaticSource{})
}

func (a *application) applyWithOrigin(next config.Config, explicitGeometry, persist bool, selected []win32.Window, reapplyWindow bool, origin win32.Window, automatic automaticSource) (err error) {
	defer func() {
		if err != nil && !errors.Is(err, errAutomaticSourceChanged) {
			a.lastError = err.Error()
			var applied *AppliedSettingsError
			if errors.As(err, &applied) {
				a.record("save_error", err.Error())
			} else {
				var backend *BackendUnavailableError
				if errors.As(err, &backend) {
					detail := ""
					if backend.Cause != nil {
						detail = backend.Cause.Error()
					}
					a.record("settings_rejected", map[string]any{"code": backend.Code, "message": backend.Message, "detail": detail})
				} else {
					a.record("settings_rejected", err.Error())
				}
			}
		}
	}()
	loaded := next
	if next.Mode == "full" && next.Capture.Transfer != config.TransferDirect && !windowCaptureAllowed(next, a.controllerPID != 0) {
		return captureConsentError()
	}
	if a.controllerPID != 0 && next.AutoWindow && next.Screen.Shape == config.ShapeConvex && next.Capture.Transfer != config.TransferDirect {
		return errors.New(locale.Text("Для выпуклого экрана сначала выберите конкретное окно.", "Select a specific window before using the curved screen."))
	}
	if len(selected) > 0 && next.Target.Kind == "window" {
		next.Target.WindowTitle = selected[0].Title
	}
	if !explicitGeometry && next.Aspect.Enabled && next.Aspect.Method != "mask" {
		owned := next.Target == a.cfg.Target && next.Aspect.Method == a.cfg.Aspect.Method && a.cfg.Aspect.Enabled &&
			((next.Aspect.Method == "window" && a.windowRestore != nil) || (next.Aspect.Method == "system" && a.displaySession != nil && !a.displayTerminalSeen))
		if !owned {
			next.Aspect.Enabled = false
			a.issue(locale.Text("Формат 4:3", "4:3 format"), locale.Text("Оконный или системный формат применяется только явным действием в настройках.", "Window or display format changes require an explicit action in settings."))
		}
	}
	plan, err := planTransition(a.cfg, next, explicitGeometry)
	if err != nil {
		return err
	}
	if a.ownsFullscreen() && next.Aspect.Enabled {
		return errors.New(locale.Text("Сначала нажмите «Вернуть окно», затем выберите 4:3.", "Restore the window before selecting 4:3."))
	}
	if reapplyWindow {
		if !explicitGeometry {
			return errors.New(locale.Text("повторное изменение окна требует явного действия", "retrying a window resize requires an explicit action"))
		}
		plan, err = explicitWindowReapply(plan, next, a.RuntimeStatus().FormatActive && a.cfg.Aspect.Method == "window")
		if err != nil {
			return err
		}
	}
	// Load/validate/compile before any OS mutation or capture replacement.
	shader, ownsShader, err := a.prepareLiveShader(next)
	if err != nil {
		return err
	}
	defer func() {
		if ownsShader {
			shader.Close()
		}
	}()
	activatingCapture := (!a.cfg.Enabled && next.Enabled) || (!a.cfg.Aspect.Enabled && next.Aspect.Enabled)
	// A game can change its caption during recovery. The explicit automatic
	// HWND must still be preflighted before lifting suspension in that case.
	resumingCapture := (next == a.cfg || automatic.handle != 0) && a.suspended && (next.Enabled || next.Aspect.Enabled)
	if plan.Capture || activatingCapture || resumingCapture || plan.ApplyWindow || plan.ApplySystem {
		// Reject a proven unsupported backend before resolving sources,
		// registering keys, hiding presentation or restoring/changing geometry.
		if plan.Capture && a.controllerPID != 0 && windowCaptureAllowed(next, true) {
			// A transition out of direct mode must also roll back cleanly
			// when there is no live source to test the capture bridge on.
			err = a.captureBridgeReady(next)
		} else {
			err = a.capturePreflight(next)
		}
		if err != nil {
			return err
		}
	}
	if !a.tray.HotkeysRegistered() {
		plan.Hotkeys = true
	}
	// Preferences alone do not select a new source. In particular, a closed
	// game must not be silently replaced by a different same-title window.
	target := a.target
	deferCapture := deferMissingCapture(plan, a.cfg, next, a.controllerPID != 0, len(selected) > 0,
		win32.SameProcess(target.Handle, target.PID) && win32.CaptureSourceAllowed(target.Handle))
	if deferCapture {
		target = win32.Window{}
	} else if needsSourceResolution(plan, len(selected) > 0) {
		target, err = a.findTarget(next, selected)
		if err != nil {
			return err
		}
	}
	if plan.Source && next.Target.Kind == "window" && target.Handle != 0 && target.Handle == a.target.Handle && target.PID == a.target.PID {
		// findTarget above has validated this live identity. A dynamic caption
		// updates saved lookup metadata but is not permission to resize again.
		hotkeys := plan.Hotkeys
		plan, err = planResolvedSourceTransition(a.cfg, next, explicitGeometry, true)
		if err != nil {
			return err
		}
		plan.Hotkeys = hotkeys
		if reapplyWindow {
			plan, err = explicitWindowReapply(plan, next, a.RuntimeStatus().FormatActive && a.cfg.Aspect.Method == "window")
			if err != nil {
				return err
			}
		}
	}
	if target.Handle != a.target.Handle || target.PID != a.target.PID {
		plan.Source, plan.Capture, plan.RestoreFormat = true, true, true
		if explicitGeometry && next.Aspect.Enabled {
			plan.ApplyWindow, plan.ApplySystem = next.Aspect.Method == "window", next.Aspect.Method == "system"
		}
	}
	var candidate *capture.Capture
	resolved := a.resolvedTransfer
	if deferCapture || next.Capture.Transfer == config.TransferDirect || (!next.Enabled && !next.Aspect.Enabled && plan.Capture) {
		resolved = ""
	} else if next.Mode == "full" && (plan.Capture || (resumingCapture && target.Handle != 0) || (activatingCapture && a.capture == nil)) {
		// Alt+Tab can minimize a fullscreen game before the user selects
		// it. WGC cannot open a zero-sized client. Keep its exact identity,
		// then let frame() open it after visibility and geometry settle.
		client, boundsErr := win32.ClientBounds(target.Handle)
		live := win32.SameProcess(target.Handle, target.PID) && win32.CaptureSourceAllowed(target.Handle)
		if waitForRestoredSource(plan, live, win32.Visible(target.Handle), boundsErr == nil && (client.W <= 0 || client.H <= 0)) {
			if err = a.captureBridgeReady(next); err != nil {
				return err
			}
			resolved = ""
		} else {
			candidate, err = a.openCandidate(next, target)
			if err != nil {
				return err
			}
		}
	}
	if candidate != nil {
		resolved = transferName(candidate.Transfer())
	}
	defer func() {
		if candidate != nil {
			if cleanup := candidate.Close(); cleanup != nil {
				a.failTerminal(cleanup, true)
				err = errors.Join(err, cleanup)
			}
		}
	}()
	// WGC startup can take long enough for an Alt+Tab. Keep the
	// candidate under deferred cleanup until we recheck the original target.
	if origin.Handle != 0 {
		if _, err = a.hotkeyWindow(origin); err != nil {
			return err
		}
	}
	if automatic.handle != 0 && !a.automaticStillCurrent(automatic) {
		return errAutomaticSourceChanged
	}
	previous, previousTarget := a.cfg, a.target
	previousMonitor := a.monitorDevice
	hadHotkeys := a.tray.HotkeysRegistered()
	if plan.Hotkeys {
		if err = a.registerHotkeys(next); err != nil {
			return err
		}
	}
	committed := false
	defer func() {
		if !committed && plan.Hotkeys {
			if !hadHotkeys {
				a.cfg.Hotkeys = next.Hotkeys // retain the first working emergency binding
				a.unsaved = true
				return
			}
			if rollback := a.registerHotkeys(previous); rollback != nil {
				a.hide()
				failure := fmt.Errorf(locale.Text("восстановление аварийных клавиш: %w", "restore emergency shortcuts: %w"), rollback)
				a.failTerminal(failure, false)
				err = errors.Join(err, failure)
			}
		}
	}()
	a.hide()
	// A projected-pointer helper stays alive after Stop(). A later direct
	// renderer would interpret that dormant helper as an active cursor and
	// reset the presentation ticket on every frame. Release it once here.
	if (next.Capture.Transfer == config.TransferDirect || next.Screen.Shape != config.ShapeConvex) && a.pointerSession != nil && a.pointerFailure == nil {
		if err = a.closeProjectedPointer(); err != nil {
			a.failTerminal(err, false)
			return err
		}
	}
	if plan.RestoreFormat || (a.ownsFullscreen() && previous.Enabled && !next.Enabled) {
		if err = a.closeCapture(); err != nil {
			return err
		}
		if err = a.restore(); err != nil {
			return err
		}
	}
	if plan.ApplyWindow || plan.ApplySystem {
		if candidate != nil {
			if err = candidate.Close(); err != nil {
				a.failTerminal(err, true)
				return err
			}
			candidate = nil // resize must start a fresh WGC session
		}
		a.cfg.Target, a.target = next.Target, target
		if next.Target.Kind == "monitor" {
			a.monitorDevice = a.monitors[next.Target.Monitor].Device
		}
		if plan.ApplyWindow {
			err = a.applyWindow43()
		} else {
			err = a.applySystem43()
		}
		if err != nil {
			a.cfg, a.target = previous, previousTarget
			a.monitorDevice = previousMonitor
			a.cfg.Aspect.Enabled = false // the previous format was already restored
			return fmt.Errorf(locale.Text("предыдущий формат снят; новый формат не применён: %w", "the previous format was restored; the new format was not applied: %w"), err)
		}
	}
	if plan.Capture && a.capture != nil {
		if err = a.closeCapture(); err != nil {
			return err
		}
	}
	if shader != a.shaderProgram {
		a.shaderProgram.Close()
		a.shaderProgram = shader
	}
	ownsShader = false
	// Preset edits and opening/closing the tray do not retry a failed capture.
	// Explicit source/backend changes or the off/on control do.
	if plan.Source || plan.Capture || plan.ApplyWindow || plan.ApplySystem || resumingCapture || previous.Enabled != next.Enabled {
		a.captureRecovery.Reset()
	}
	sameSource := previousTarget.Handle == target.Handle && previousTarget.PID == target.PID
	a.automatic.committedSource(previous, next, automatic.handle != 0 && sameSource)
	if !sameSource || plan.Capture || previous.Enabled != next.Enabled {
		a.direct.rejected = directEndpoint{}
	}
	if !sameSource {
		a.order = overlayOrder{}
	}
	a.cfg, a.target = next, target
	a.resolvedTransfer = resolved
	a.resetFrameMetrics()
	if next.Target.Kind == "monitor" {
		a.monitorDevice = a.monitors[next.Target.Monitor].Device
	}
	if candidate != nil {
		a.capture, candidate = candidate, nil
	}
	a.suspended = false
	a.lastError = ""
	if !next.Enabled && a.canFollowForeground() {
		a.waitForActiveWindow()
	} else if !next.Enabled && !next.Aspect.Enabled {
		a.setPhase("disabled", locale.Text("Эффект выключен", "Effect disabled"))
	} else {
		a.setPhase("ready", locale.Text("Настройки применены; ожидается активное окно источника", "Settings applied; waiting for the source window to become active"))
	}
	committed = true
	if persist {
		if err = config.Save(a.configPath, a.profileForDisk()); err != nil {
			a.unsaved = true
			return &AppliedSettingsError{Err: err}
		}
		a.unsaved = false
	} else if automatic.handle == 0 {
		a.unsaved = next != loaded
	}
	a.record("settings_applied", map[string]any{"mode": next.Mode, "transfer": next.Capture.Transfer, "preset": next.Preset, "format": next.Aspect.Method, "format_enabled": next.Aspect.Enabled})
	return nil
}
