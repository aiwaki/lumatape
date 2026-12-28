package main

import (
	"testing"
	"time"
)

func TestSmokePeriod(t *testing.T) {
	for _, tc := range []struct {
		enabled bool
		fps     int
		want    time.Duration
		ok      bool
	}{
		{false, 0, 0, true},
		{true, 0, 0, true},
		{false, 240, 0, false},
		{true, -1, 0, false},
		{true, 1, time.Second, true},
		{true, 240, time.Second / 240, true},
		{true, 500, time.Second / 500, true},
		{true, 501, 0, false},
	} {
		got, err := smokePeriod(tc.enabled, tc.fps)
		if got != tc.want || (err == nil) != tc.ok {
			t.Errorf("smoke=%t fps=%d: period=%s err=%v", tc.enabled, tc.fps, got, err)
		}
	}
}

func TestSmokeDeadlineSkipsMissedFrames(t *testing.T) {
	start := time.Now()
	for _, fps := range []int{1, 144, 240, 500} {
		period, err := smokePeriod(true, fps)
		if err != nil {
			t.Fatal(err)
		}
		for _, elapsed := range []time.Duration{0, period / 3, period, period + 1, time.Hour} {
			done := start.Add(elapsed)
			next := nextSmokePaint(start, done, period)
			if !next.After(done) || next.Sub(done) > period || next.Sub(start)%period != 0 {
				t.Fatalf("period=%s, elapsed=%s, scheduled at %s", period, elapsed, next.Sub(start))
			}
		}
	}
}
