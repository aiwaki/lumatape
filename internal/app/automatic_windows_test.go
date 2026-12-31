//go:build windows

package app

import (
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/control"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func TestWindowsAutomaticOffBarrierAndEmergencyPrivacy(t *testing.T) {
	for _, sessionOnly := range []bool{false, true} {
		in, writer := io.Pipe()
		out := &emergencyOutput{}
		server := control.New(in, out)
		t.Cleanup(func() { _ = writer.Close(); _ = server.Close() })
		cfg := config.Default()
		cfg.AutoWindow = true
		cfg.Capture.Transfer = config.TransferAuto
		cfg = automaticDraft(cfg, "private tab")
		a := &application{cfg: cfg, control: server, controllerPID: uint32(os.Getpid()), tray: &win32.Tray{}, configPath: filepath.Join(t.TempDir(), "state.json")}
		a.automatic.frameFailed(true, errAutomaticNoFrames, captureRecoveryGate{})
		if !a.automatic.scheduleFrameRetry(time.Now()) {
			t.Fatal("expected a pending capture retry")
		}
		a.automatic.lostFocus = true
		a.automatic.retries, a.automatic.recheck = 1, time.Now().Add(time.Second)
		if err := a.save(); err != nil {
			t.Fatal(err)
		}
		raw, err := os.ReadFile(a.configPath)
		if err != nil || strings.Contains(string(raw), "private tab") {
			t.Fatalf("auto capture persisted a window title: %v", err)
		}
		payload := json.RawMessage(`{}`)
		if sessionOnly {
			payload = json.RawMessage(`{"session_only":true}`)
		}
		a.executeControl(control.Request{ID: "off", Type: "emergency", Payload: payload})
		if a.cfg.Enabled || !a.suspended || !a.automatic.paused || a.emergencyBarrier.sequence != 1 || a.phase != "disabled" || a.cfg.AutoWindow != sessionOnly {
			t.Fatalf("unexpected off state session=%v %+v", sessionOnly, a.cfg)
		}
		if !a.automatic.recheck.IsZero() || a.automatic.retries != 0 || !a.automatic.retryFrameAt.IsZero() || a.automatic.canRetryFrame(automaticSource{direct: true}) {
			t.Fatal("late preflight or direct presentation could revive Off")
		}
		loaded, err := loadStartupConfig(a.configPath, true)
		if err != nil || loaded.Enabled || loaded.Aspect.Enabled || loaded.AutoWindow != sessionOnly || loaded.Target.WindowTitle != "" {
			t.Fatalf("persisted Off or migration changed intent: %+v %v", loaded, err)
		}
		a.executeControl(control.Request{ID: "stale", Type: "resume_auto", Payload: json.RawMessage(`{"expected_emergency_sequence":0}`)})
		if a.cfg.Enabled || !a.automatic.paused || a.canFollowForeground() {
			t.Fatal("stale resume re-enabled auto")
		}
		_ = writer.Close()
		if err := server.Close(); err != nil || !strings.Contains(out.String(), "stale_emergency_sequence") {
			t.Fatalf("stale resume was not rejected by barrier: %v", err)
		}
	}
}

func TestAutomaticStartupSkipsControllerAndOwnWindow(t *testing.T) {
	if w, stamp, ok := win32.AutomaticWindow(0, uint32(os.Getpid())); ok || stamp != 0 || w.Handle != 0 {
		t.Fatal("automatic selection accepted null foreground")
	}
	if w, stamp, ok := win32.AutomaticWindow(win32.Foreground(), 0); ok || stamp != 0 || w.Handle != 0 {
		t.Fatal("automatic selection permitted in standalone mode")
	}
}
