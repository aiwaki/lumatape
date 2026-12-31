package main

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
)

func TestStartupDeadlineAbortsPipesBeforeLateProcessCompletion(t *testing.T) {
	release := make(chan struct{})
	late := make(chan error, 1)
	var aborted atomic.Bool
	start := time.Now()
	err := startWithDeadline(func() error { <-release; return nil }, 20*time.Millisecond,
		func() { aborted.Store(true) }, func(err error) { late <- err })
	if !errors.Is(err, errStartupTimeout) || !aborted.Load() || time.Since(start) > time.Second {
		t.Fatalf("unbounded start or missing pipe abort: %v, aborted=%v", err, aborted.Load())
	}
	select {
	case <-late:
		t.Fatal("cleanup ran before process creation finished")
	default:
	}
	close(release)
	select {
	case err := <-late:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(time.Second):
		t.Fatal("late child result was not handed to cleanup")
	}
}

func TestStartupFailureDoesNotUseLateChildCleanup(t *testing.T) {
	want := errors.New("native startup failed")
	var touched atomic.Bool
	err := startWithDeadline(func() error { return want }, time.Second,
		func() { touched.Store(true) }, func(error) { touched.Store(true) })
	if !errors.Is(err, want) || touched.Load() {
		t.Fatalf("normal failure lost: %v, timeout cleanup=%v", err, touched.Load())
	}
}

func TestSmokeProfilesSurviveDesktopMigrationWithoutImplicitCapture(t *testing.T) {
	for _, testCase := range []string{"lifecycle", "eof", "presets", "capabilities", "shaders", "capture-health", "borderless"} {
		t.Run(testCase, func(t *testing.T) {
			profile := idleProfile(testCase)
			data, err := json.Marshal(profile)
			if err != nil {
				t.Fatal(err)
			}
			path := filepath.Join(t.TempDir(), "config.json")
			if err = os.WriteFile(path, data, 0600); err != nil {
				t.Fatal(err)
			}
			cfg, err := config.LoadDesktop(path)
			if err != nil {
				t.Fatal(err)
			}
			allowed := testCase == "capabilities" || testCase == "shaders"
			if cfg.AutoWindow || cfg.Enabled || cfg.Aspect.Enabled || cfg.Target.Kind != "window" || cfg.Target.WindowTitle != "" ||
				cfg.Mode != profile["mode"] || cfg.Capture.AllowWindowCapture != allowed || cfg.Capture.Transfer != profile["capture"].(map[string]any)["transfer"] {
				t.Fatalf("unexpected startup state: %+v", cfg)
			}
			if !allowed && cfg.Mode != "overlay" && cfg.Capture.Transfer != "direct" {
				t.Fatal("missing direct default")
			}
		})
	}
}

func TestExplicitCaptureFlagsSurviveIPCDecoding(t *testing.T) {
	for _, transfer := range []string{"direct", "auto", "gpu", "compatibility"} {
		profile := idleProfile("presets")
		profile["capture"] = captureChoice(transfer)
		data, err := json.Marshal(profile)
		if err != nil {
			t.Fatal(err)
		}
		cfg, err := config.Decode(data)
		if err != nil {
			t.Fatal(err)
		}
		if cfg.Capture.Transfer != transfer || cfg.Capture.AllowWindowCapture != (transfer != "direct") || captureSelected(profile, transfer) != cfg.Capture.AllowWindowCapture {
			t.Fatalf("wrong capture selection: %+v", cfg.Capture)
		}
		for _, bad := range []any{false, nil, "true", float64(1)} {
			profile["capture"].(map[string]any)["allow_window_capture"] = bad
			if captureSelected(profile, transfer) {
				t.Fatalf("invalid consent accepted: %v", bad)
			}
		}
		delete(profile["capture"].(map[string]any), "allow_window_capture")
		if captureSelected(profile, transfer) {
			t.Fatal("missing consent accepted")
		}
	}
}
