package app

import (
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/platform/capture"
)

func TestCompatibilityTransferIsExplicit(t *testing.T) {
	c := config.Default()
	c.Mode = "full"
	if compatibilityCapture(c) || captureTransfer(c) != capture.TransferGPU {
		t.Fatal("default Full silently enabled CPU transfer")
	}
	c.Capture.Transfer = config.TransferCompatibility
	if !compatibilityCapture(c) || captureTransfer(c) != capture.TransferCompatibility {
		t.Fatal("explicit CPU transfer ignored")
	}
	c.Mode = "overlay"
	if compatibilityCapture(c) {
		t.Fatal("stored CPU preference enabled capture in Lightweight")
	}
}

func TestAllTransfersFollowDisplayRefresh(t *testing.T) {
	for _, mode := range []struct{ hz, want uint32 }{
		{0, 60}, {1, 60}, {20, 20}, {30, 30}, {32, 32}, {50, 50}, {59, 59},
		{60, 60}, {75, 75}, {120, 120}, {144, 144}, {165, 165}, {240, 240}, {360, 360}, {1000, 1000}, {1001, 60},
	} {
		got := presentationInterval(mode.hz)
		if got != time.Second/time.Duration(mode.want) {
			t.Fatalf("display at %d Hz: interval %v, want %d FPS", mode.hz, got, mode.want)
		}
	}
}

func TestSnapshotsCannotMasqueradeAsFull(t *testing.T) {
	c := config.Default()
	if validateSnapshotRequest(c, "snapshot.png", 60, 90) == nil {
		t.Fatal("Lightweight snapshot accepted as game image")
	}
	c.Mode = "full"
	if err := validateSnapshotRequest(c, "snapshot.png", 60, 90); err != nil {
		t.Fatal(err)
	}
	if validateSnapshotRequest(c, "snapshot.png", 0, 90) == nil || validateSnapshotRequest(c, "snapshot.png", 60, 30) == nil {
		t.Fatal("impossible snapshot threshold accepted")
	}
	if err := validateSnapshotRequest(c, "", 0, 0); err != nil {
		t.Fatal("snapshot constraints leaked into ordinary rendering")
	}
}

func TestCaptureConsentAtSourceAndTransferBoundaries(t *testing.T) {
	for _, mode := range []string{"full", "overlay"} {
		for _, transfer := range []string{config.TransferDirect, config.TransferAuto, config.TransferGPU, config.TransferCompatibility, "unknown"} {
			for _, allow := range []bool{false, true} {
				c := config.Default()
				c.Target = config.Target{Kind: "window", WindowTitle: "game"}
				c.Mode, c.Capture = mode, config.CaptureSettings{Transfer: transfer, AllowWindowCapture: allow}
				canCapture := mode == "full" && transfer != "unknown" && transfer != config.TransferDirect
				if windowCaptureAllowed(c, false) != canCapture || windowCaptureAllowed(c, true) != (allow && canCapture) {
					t.Fatalf("wrong permission %s %+v", mode, c.Capture)
				}
				if got := dxOptions(c) != 0; got != (mode == "full" && transfer == config.TransferDirect && !allow) {
					t.Fatalf("wrong direct permission %s %+v", mode, c.Capture)
				}
				if dxOptions(c) != 0 && windowCaptureAllowed(c, true) {
					t.Fatal("direct and capture simultaneously active")
				}
				if err := validateSnapshotRequest(c, "frame.png", 1, 1); (err == nil) != canCapture {
					t.Fatalf("snapshot permission bypass %s %+v", mode, c.Capture)
				}
				if !allow {
					off := c
					off.Enabled = false
					on, err := toggleDraft(off, false, true, true)
					if err != nil || windowCaptureAllowed(on, true) || windowCaptureAllowed(automaticDraft(off, "another"), true) {
						t.Fatalf("automatic follow or hotkey authorized WGC %s %+v", mode, c.Capture)
					}
				}
			}
		}
	}
}
