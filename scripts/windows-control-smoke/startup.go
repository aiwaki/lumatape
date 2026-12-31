package main

import (
	"errors"
	"time"
)

var errStartupTimeout = errors.New("process creation deadline expired; parent pipes closed, no force-kill performed")

// CreateProcess itself has no cancellation contract. Keep its lifetime separate
// from the helper's deadline: closing the parent pipe ends makes an eventual
// child see EOF, while lateResult owns cleanup after Start actually returns.
func startWithDeadline(start func() error, timeout time.Duration, abort func(), lateResult func(error)) error {
	started := make(chan error, 1)
	go func() { started <- start() }()
	timer := time.NewTimer(timeout)
	defer timer.Stop()
	select {
	case err := <-started:
		return err
	case <-timer.C:
		abort()
		go func() { lateResult(<-started) }()
		return errStartupTimeout
	}
}

// Capture is a deliberate action in this helper, just as it is in Settings.
// The only dynamic value here comes from validated capture-health options.
func captureChoice(transfer string) map[string]any {
	return map[string]any{"transfer": transfer, "allow_window_capture": transfer == "auto" || transfer == "gpu" || transfer == "compatibility"}
}

func captureSelected(cfg map[string]any, transfer string) bool {
	capture, ok := cfg["capture"].(map[string]any)
	return ok && cfg["mode"] == "full" && capture["transfer"] == transfer && capture["allow_window_capture"] == true
}

func idleProfile(testCase string) map[string]any {
	// Both Parallels fixtures verify the GPU preflight result before
	// their first Apply. The other cases opt in only during execution.
	mode, capture := "full", captureChoice("direct")
	switch testCase {
	case "capabilities", "shaders":
		capture = captureChoice("auto")
	case "borderless":
		mode, capture = "overlay", map[string]any{"transfer": "gpu", "allow_window_capture": false}
	}
	return map[string]any{
		"enabled": false, "auto_window": false, "mode": mode,
		"target": map[string]any{"kind": "window"}, "capture": capture,
	}
}
