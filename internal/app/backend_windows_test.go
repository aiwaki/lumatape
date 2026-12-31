//go:build windows

package app

import (
	"errors"
	"testing"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/platform/capture"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func TestKnownUnavailableGPURejectsBeforeSourceKeysCaptureOrGeometry(t *testing.T) {
	current := config.Default()
	current.Mode, current.Capture.Transfer = "full", config.TransferCompatibility
	current.Target = config.Target{Kind: "window", WindowTitle: "owned game"}
	current.Aspect.Enabled, current.Aspect.Method = true, "window"
	owned := &capture.Capture{}
	a := &application{cfg: current, capture: owned, target: win32.Window{Handle: 123, PID: 456},
		gpuCapability: CapabilityStatus{State: "unavailable", Code: "gpu_interop_unavailable"}}
	// No tray/API/library: touching source, hotkeys, capture or geometry before
	// this global preflight would enter Win32 with invalid fixture ownership.
	next := current
	next.Capture.Transfer = config.TransferGPU
	err := a.ApplyDraft(next)
	var backend *BackendUnavailableError
	if !errors.As(err, &backend) || backend.Code != "gpu_interop_unavailable" {
		t.Fatalf("expected typed preflight rejection: %v", err)
	}
	if a.cfg != current || a.capture != owned || a.target.Handle != 123 || a.target.PID != 456 || a.quit || a.unsaved {
		t.Fatal("unsupported GPU request changed the working config, capture, source or lifecycle")
	}
	for _, safe := range []config.Config{current, func() config.Config { c := current; c.Enabled = false; return c }()} {
		if err := a.capturePreflight(safe); err != nil {
			t.Fatalf("GPU probe blocked explicit CPU/disable: %v", err)
		}
	}
}

func TestGPUProbeAbsenceAndNativeOpenFailureRemainDistinct(t *testing.T) {
	a := &application{}
	a.setCaptureCapability(config.TransferGPU, gpuUnavailable(capture.ErrGPUInteropUnavailable, true))
	if a.gpuCapability.State != "unavailable" || a.cpuCapability.State != "" {
		t.Fatal("confirmed GPU prerequisite absence affected CPU capability")
	}
	// ABI v1's old diagnostic also covers a NULL extension query; its string
	// alone must not turn a failed live Open into a proven missing extension.
	a.setCaptureCapability(config.TransferGPU, gpuUnavailable(errors.New("legacy native prerequisite failure"), true))
	if a.gpuCapability.State != "failed" || a.gpuCapability.Code != "gpu_interop_unavailable" {
		t.Fatalf("ambiguous native failure became confirmed extension absence: %+v", a.gpuCapability)
	}
	a.setCaptureCapability(config.TransferGPU, nil)
	if a.gpuCapability.State != "available" || a.gpuCapability.Code != "" {
		t.Fatal("successful live open did not establish availability")
	}
}

func TestIdempotentDisableDoesNotRetrySuspendedUnavailableCapture(t *testing.T) {
	c := config.Default()
	c.Enabled, c.Mode, c.Capture.Transfer = false, "full", config.TransferGPU
	c.Target = config.Target{Kind: "window", WindowTitle: "closed game"}
	c.Aspect.Enabled, c.Aspect.Method = true, "window"
	a := &application{cfg: c, suspended: true, unsaved: true,
		gpuCapability: CapabilityStatus{State: "unavailable", Code: "gpu_interop_unavailable"}}
	for range 2 {
		if err := a.disableFilter(); err != nil {
			t.Fatalf("off retried unavailable capture: %v", err)
		}
		if a.cfg != c || !a.unsaved || a.quit || a.emergencyBarrier.sequence != 0 {
			t.Fatal("repeated off mutated independent format/preferences/recovery intent")
		}
	}
}

func TestUnavailableGPUActivationFromSavedProfileRejectsBeforeCommit(t *testing.T) {
	for _, activate := range []string{"filter", "window-format", "format-method"} {
		t.Run(activate, func(t *testing.T) {
			c := config.Default()
			c.Enabled, c.Mode, c.Capture.Transfer = false, "full", config.TransferGPU
			c.Target = config.Target{Kind: "window", WindowTitle: "saved game"}
			if activate == "format-method" {
				c.Aspect.Enabled = true
			}
			next := c
			if activate == "filter" {
				next.Enabled = true
			} else {
				next.Aspect.Enabled, next.Aspect.Method = true, "window"
			}
			plan, err := planTransition(c, next, true)
			if err != nil || plan.Capture {
				t.Fatalf("fixture must use same capture choice: %+v %v", plan, err)
			}
			a := &application{cfg: c, target: win32.Window{Handle: 123, PID: 456},
				gpuCapability: CapabilityStatus{State: "unavailable", Code: "gpu_interop_unavailable"}}
			var failure *BackendUnavailableError
			if err := a.ApplyDraft(next); !errors.As(err, &failure) {
				t.Fatalf("activation bypassed known-unavailable preflight: %v", err)
			}
			if a.cfg != c || a.capture != nil || a.windowRestore != nil || a.displaySession != nil || a.unsaved || a.quit {
				t.Fatal("failed same-profile activation changed preferences/native ownership")
			}
		})
	}
}

func TestMinimizedSelectionStillNeedsCaptureBridge(t *testing.T) {
	c := config.Default()
	c.Mode = "full"
	a := application{captureError: errors.New("DLL missing")}
	for _, kind := range []string{config.TransferGPU, config.TransferAuto, config.TransferCompatibility} {
		c.Capture.Transfer = kind
		if err := a.captureBridgeReady(c); err == nil {
			t.Fatalf("missing DLL accepted for %s", kind)
		}
	}
	a.library = &capture.Library{} // legacy bridge without compatibility methods
	if err := a.captureBridgeReady(c); err == nil {
		t.Fatal("legacy DLL accepted for CPU")
	}
	c.Capture.Transfer = config.TransferAuto
	a.gpuCapability = CapabilityStatus{State: "unavailable", Code: "gpu_interop_unavailable"}
	if err := a.captureBridgeReady(c); err == nil {
		t.Fatal("unavailable GPU with no CPU fallback accepted")
	}
}

func TestDirectWindowsCaptureGuardAndFailedSwitch(t *testing.T) {
	current := config.Default()
	current.Target = config.Target{Kind: "window", WindowTitle: "owned game"}
	current.Mode, current.Capture.Transfer = "full", config.TransferDirect
	a := &application{cfg: current, controllerPID: 77, directory: t.TempDir(), target: win32.Window{Handle: 123, PID: 456}}
	a.direct = directSession{ticket: 0x4b5, generation: 0x400, directEndpoint: directEndpoint{keys: dx9Keys, target: 123, host: 7}}
	session := a.direct
	// A fake active command and no tray make any touch of presentation
	// before rejecting the switch a hard failure, even in a headless test.
	if err := a.capturePreflight(current); err != nil {
		t.Fatal(err)
	}
	for _, transfer := range []string{config.TransferDirect, config.TransferAuto, config.TransferGPU, config.TransferCompatibility} {
		next := current
		next.Capture.Transfer = transfer
		if candidate, err := a.openCandidate(next, a.target); err == nil || candidate != nil {
			t.Errorf("opened unapproved capture %s", transfer)
		}
		if transfer != config.TransferDirect && a.ApplyDraft(next) == nil {
			t.Fatalf("unapproved transfer %s committed", transfer)
		}
		if a.captureError != nil || a.library != nil || a.direct != session || a.cfg != current {
			t.Fatalf("unapproved transfer %s loaded bridge or changed active session", transfer)
		}
	}
	for _, transfer := range []string{config.TransferAuto, config.TransferGPU, config.TransferCompatibility} {
		next := current
		next.Capture = config.CaptureSettings{Transfer: transfer, AllowWindowCapture: true}
		if err := a.ApplyDraft(next); err == nil || a.captureError == nil {
			t.Fatalf("capture transition did not validate missing DLL for %s: %v", transfer, err)
		}
		if a.direct != session || a.cfg != current || a.quit || a.suspended || a.unsaved {
			t.Fatalf("failed %s switch disabled direct presentation", transfer)
		}
	}
}

func TestDirectConvexDoesNotStartProjectedPointer(t *testing.T) {
	c := config.Default()
	c.Target = config.Target{Kind: "window", WindowTitle: "game"}
	c.Mode, c.Capture.Transfer, c.AutoWindow = "full", config.TransferDirect, true
	c.Screen.Shape, c.InputMode = config.ShapeConvex, "keyboard-gamepad"
	c.Aspect.SourceDAR, c.Aspect.Scale = 4.0/3, geometry.Crop
	a := &application{cfg: c, controllerPID: 77, directory: t.TempDir()}
	if err := a.capturePreflight(c); err != nil {
		t.Fatal(err)
	}
	p := presentation{Bounds: geometry.Rect{W: 3440, H: 1440}}
	if err := a.prepareProjectedPointer(p, p.Bounds.Size()); err != nil {
		t.Fatal(err)
	}
	if err := a.updateProjectedPointer(p, p.Bounds.Size(), 0); err != nil {
		t.Fatal(err)
	}
	if err := a.ensureProjectedPointer(); err == nil {
		t.Fatal("worker startup accepted in-game mode")
	}
	if err := a.frame(); err != nil || a.phase != "waiting-source" {
		t.Fatalf("unexpected missing source behavior: %q %v", a.phase, err)
	}
	if a.pointerSession != nil || a.pointerFailure != nil || a.pointerEngaged || a.captureError != nil || a.library != nil || a.capture != nil || a.visible {
		t.Fatal("direct scene started the cursor worker, capture or overlay")
	}
}

func TestDirectWaitingAndRejectionNeverLoadCapture(t *testing.T) {
	c := config.Default()
	c.Mode, c.Capture.Transfer, c.Target.Kind, c.Enabled = "full", config.TransferDirect, "window", false
	a := &application{cfg: c, controllerPID: 77, directory: t.TempDir()}
	if err := a.frame(); err != nil {
		t.Fatal(err)
	}
	if _, got := a.automaticCandidate(0); got.handle != 0 {
		t.Fatal("unregistered game was selected")
	}
	c.Shader.ID = "absent"
	if shader, owns, err := a.prepareLiveShader(c); shader != nil || owns || err != nil {
		t.Fatal("dormant shader was loaded for direct presentation")
	}
	for _, key := range []*directKeys{dx9Keys, dx11Keys, dx12Keys, vulkanKeys, openGLKeys} {
		for _, reason := range []string{"timeout", "error", "windowed-incompatible"} {
			ep := directEndpoint{keys: key, host: 7, target: 1}
			a.rejectDirect(ep, reason)
			s := a.RuntimeStatus()
			if s.Phase != "waiting-source" || s.Backend != "" || s.EffectActive || s.Reason == "" || s.LastError != "" || a.direct.observe(ep) {
				t.Fatalf("wrong direct refusal state %s/%s: %+v", key.api, reason, s)
			}
			ep.host++
			if !a.direct.observe(ep) {
				t.Fatalf("replacement host ignored after %s", reason)
			}
		}
	}
	if a.captureError != nil || a.library != nil || a.capture != nil || a.suspended {
		t.Fatal("direct waiting or refusal entered window capture or suspended")
	}
}
