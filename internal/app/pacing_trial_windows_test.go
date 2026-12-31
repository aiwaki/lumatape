//go:build windows

package app

import (
	"os"
	"path/filepath"
	"runtime"
	"syscall"
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/pacing"
	"github.com/aiwaki/lumatape/internal/platform/glfw"
)

// Opt in with an absolute path to the packaged engine directory. Only the
// input timings are synthetic. Read back the driver on a real hidden context.
func TestCadenceTrialWGL(t *testing.T) {
	dir := os.Getenv("LUMATAPE_TEST_ENGINE_DIR")
	if dir == "" {
		t.Skip("requires a local GLFW package and an interactive desktop")
	}
	if !filepath.IsAbs(dir) {
		t.Fatal("absolute engine path required")
	}
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	api, err := glfw.Open(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer api.Close()
	w, err := api.NewOverlay()
	if err != nil {
		t.Fatal(err)
	}
	defer w.Close()
	if !api.ConfigureVSync() {
		t.Skip("swap control unavailable")
	}
	get := api.GLProc("wglGetSwapIntervalEXT")
	a := application{api: api, window: w, pacingInterval: presentationInterval(144)}
	a.pacer = pacing.New(a.pacingInterval, true)
	check := func(want uintptr) {
		t.Helper()
		interval, _, _ := syscall.SyscallN(get)
		if int32(interval) != int32(want) || a.pacer.UsingTimer() != (want == 0) {
			t.Fatalf("timer=%v, WGL interval=%d, want %d", a.pacer.UsingTimer(), interval, want)
		}
		if err := w.Swap(); err != nil {
			t.Fatal(err)
		}
	}
	for _, fps := range []int{45, 120} {
		now := time.Unix(1000, 0)
		a.metrics = NewFrameMetrics(now)
		a.checkGPUCadence(now)
		check(1)
		for index, rate := range []int{45, 45, fps} {
			end := a.pacingTrial.next
			for i := 0; i <= rate*2; i++ {
				at := end.Add(-frameRateWindow + time.Duration(i)*time.Second/time.Duration(rate))
				a.metrics.Observe(at, FrameMetricSample{FrameRateContext: frameRateContext(true, false, a.pacer.UsingTimer(), 144), Presented: true, CaptureAvailable: true, CaptureFresh: true, ReleaseMS: 15})
			}
			a.checkGPUCadence(end)
			if index == 1 || index == 2 && fps == 120 {
				check(0)
			} else {
				check(1)
			}
		}
		a.resetPacingTrial()
		check(1)
	}
}
