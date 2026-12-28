package main

import (
	"bytes"
	"encoding/json"
	"slices"
	"testing"
	"time"
)

// Exercise the actual summarizer and serializer used by capture-health.
func TestCaptureComparison(t *testing.T) {
	var report []comparisonRow
	parent := []string{"Path=demo", "lumatape_WGC_interval=system", "OTHER=keep"}
	runs := append(comparisonRuns[:], captureRun{name: "cpu", cpu: true})
	for i, r := range runs {
		expected := []string{"Path=demo", "OTHER=keep"}
		if i == 0 {
			expected = append(expected, "LUMATAPE_WGC_INTERVAL=system")
		}
		if env := r.environment(parent); !slices.Equal(env, expected) || parent[1] != "lumatape_WGC_interval=system" {
			t.Fatalf("environment %v parent %v", env, parent)
		}
		c := captureContext{Backend: "full-gpu", Pacing: "vsync", RefreshHz: 120, WGCSystemDefault: i == 0, WGCIntervalUS: 1000}
		if i == 0 {
			c.WGCIntervalUS = 16000
		}
		if r.cpu {
			c.Backend, c.Pacing = "full-compatibility", "timer"
		} else if i == 2 {
			c.Pacing = "timer"
		}
		expectedPresent := 120.0
		intervals := map[string]any{}
		for _, stage := range captureIntervals {
			start := time.Unix(10, 0)
			end := start.Add(stage.duration)
			present, fresh, ms := expectedPresent, 30., 0.
			paints := uint64(1)
			if stage.animate {
				paints += uint64(stage.duration.Seconds() * 60)
			} else {
				fresh = 0
			}
			rates := captureRates{captureContext: c, PresentFPS: &present, FreshFrameFPS: &fresh, AcquireMS: &ms, ReleaseMS: &ms, SwapMS: &ms, SampleSeconds: 2, ObservedAt: &end, LastFreshFrameAt: &end}
			summary, err := summarizeCapture(stage, start, end, 1, paints, []captureRates{rates})
			if err != nil {
				t.Fatal(err)
			}
			intervals[stage.name] = summary
		}
		blob, err := json.Marshal(map[string]any{"intervals": intervals, "title": "PRIVATE"})
		if err != nil {
			t.Fatal(err)
		}
		rows, err := r.rows(blob)
		if err != nil {
			t.Fatal(err)
		}
		if len(rows) != 3 || rows[0].Paints != 60 || rows[0].Fresh != 30 || rows[1].Fresh != 0 || rows[2].Presented != expectedPresent || rows[2].Pacing != c.Pacing {
			t.Fatalf("%+v", rows)
		}
		report = append(report, rows...)
		if r.cpu {
			if r.transfer() != "compatibility" || rows[0].Run != "cpu" {
				t.Fatal("wrong CPU run")
			}
			outdated := bytes.ReplaceAll(blob, []byte(`"refresh_hz":120`), []byte(`"refresh_hz":120,"cpu_cap_fps":60`))
			if _, err := r.rows(outdated); err == nil {
				t.Fatal("old CPU ceiling accepted")
			}
		}
		for _, invalid := range [][]byte{
			bytes.ReplaceAll(blob, []byte(c.Backend), []byte("lightweight")),
			bytes.ReplaceAll(blob, []byte("median_swap_ms"), []byte("missing")),
			bytes.ReplaceAll(blob, []byte("resumed"), []byte("missing")),
		} {
			if _, err := r.rows(invalid); err == nil {
				t.Fatal("mismatched or incomplete run accepted")
			}
		}
		if i != 0 {
			if _, err := comparisonRuns[0].rows(blob); err == nil {
				t.Fatal("candidate accepted as baseline")
			}
		}
		if i == 1 {
			if _, err := comparisonRuns[2].rows(blob); err == nil {
				t.Fatal("vsync accepted as timer")
			}
		}
	}
	data, err := json.Marshal(report)
	if err != nil || len(report) != 12 || bytes.Contains(data, []byte("PRIVATE")) {
		t.Fatalf("comparison %#v %v", report, err)
	}
}
