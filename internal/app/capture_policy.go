package app

import (
	"errors"
	"fmt"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/capture"
)

// Keep the capture boundary independent of host availability, title, focus
// and retry state. An unmarked transfer is valid only for standalone CLI use.
func windowCaptureAllowed(c config.Config, controlled bool) bool {
	if c.Mode != "full" || controlled && !c.Capture.AllowWindowCapture {
		return false
	}
	switch c.Capture.Transfer {
	case config.TransferAuto, config.TransferGPU, config.TransferCompatibility:
		return true
	}
	return false
}

func captureConsentError() error {
	return errors.New(locale.Text("Захват окна выключен. Выберите его в настройках производительности.", "Window capture is off. Select it in Performance."))
}

func validateSnapshotRequest(c config.Config, path string, after, maxFrames int) error {
	if path == "" {
		return nil
	}
	if !windowCaptureAllowed(c, false) {
		return fmt.Errorf("--snapshot requires --mode full and window capture (--capture-transfer auto, gpu or compatibility)")
	}
	if after < 1 || (maxFrames > 0 && after > maxFrames) {
		return fmt.Errorf("--snapshot-after-frames must be positive and no larger than --frames")
	}
	return nil
}

func compatibilityCapture(c config.Config) bool {
	return c.Mode == "full" && c.Capture.Transfer == config.TransferCompatibility
}

func captureTransfer(c config.Config) capture.Transfer {
	if c.Capture.Transfer == config.TransferCompatibility {
		return capture.TransferCompatibility
	}
	return capture.TransferGPU
}

// Diagnostic A/B only. Swap control changes independently of the refresh budget.
func forceGPUTimer(resolved config.Config, preference string) bool {
	return preference == "timer" && resolved.Mode == "full" && resolved.Capture.Transfer == config.TransferGPU
}

// Both transfers share the monitor budget. A slower CPU readback reuses
// the previous texture while one copy is pending, without queuing more work.
func presentationInterval(refreshHz uint32) time.Duration {
	if refreshHz < 2 || refreshHz > 1000 {
		refreshHz = 60
	}
	return time.Second / time.Duration(refreshHz)
}

// Fallback never changes the saved preference and never hides unrelated WGC,
// window, HDR or resource cleanup failures behind a different capture path.
func shouldFallbackCapture(preference, attempted string, err error) bool {
	if preference != config.TransferAuto || attempted != config.TransferGPU || err == nil {
		return false
	}
	if isMissingGPUInterop(err) {
		return true
	}
	var backend *BackendUnavailableError
	if errors.As(err, &backend) {
		switch backend.Code {
		case "gpu_interop_unavailable", "hdr_gpu_interop_unavailable", "bgra_sharing_unavailable":
			return true
		}
	}
	return false
}
