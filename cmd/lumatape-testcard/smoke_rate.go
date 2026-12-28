package main

import (
	"fmt"
	"time"
)

func smokePeriod(smoke bool, fps int) (time.Duration, error) {
	switch {
	case fps == 0:
		return 0, nil
	case !smoke:
		return 0, fmt.Errorf("--smoke-fps requires --capture-smoke")
	case fps < 1 || fps > 500:
		return 0, fmt.Errorf("--smoke-fps must be 1–500 or 0 for WM_TIMER")
	}
	return time.Second / time.Duration(fps), nil
}

// Keep a stable cadence across timer jitter. If GDI took more than a frame,
// skip missed deadlines instead of painting a burst of catch-up frames.
func nextSmokePaint(due, finished time.Time, interval time.Duration) time.Time {
	return finished.Add(interval - finished.Sub(due)%interval)
}
