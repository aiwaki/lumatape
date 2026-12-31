package main

import (
	"encoding/json"
	"fmt"
	"math"
	"strings"
)

const intervalVariable = "LUMATAPE_WGC_INTERVAL"

type captureRun struct {
	name                           string
	system, timer, cpu, fullscreen bool
}

var comparisonRuns = [...]captureRun{
	{name: "windows", system: true},
	{name: "candidate"},
	{name: "timer", timer: true},
}

func (r captureRun) transfer() string {
	if r.cpu {
		return "compatibility"
	}
	return "gpu"
}

// Only child processes receive this override. Do not inherit a developer's
// interval setting into either of the candidate runs (keys ignore case on Windows).
func (r captureRun) environment(parent []string) []string {
	var result []string
	for _, pair := range parent {
		name, _, _ := strings.Cut(pair, "=")
		if !strings.EqualFold(name, intervalVariable) {
			result = append(result, pair)
		}
	}
	if r.system {
		result = append(result, intervalVariable+"=system")
	}
	return result
}

// This whitelist is the only shareable output. The private control trace
// contains the user's source catalogue, including other window titles.
type comparisonRow struct {
	HDRWhite                     float32 `json:"HDRWhite,omitempty"`
	Run, Stage, Pacing           string
	DisplayHz                    uint32
	WgcUs                        int32
	Paints, Fresh, Presented     float64
	AcquireMs, ReleaseMs, SwapMs float64
	P95ms, MaxGapMs              *float64
}

func (r captureRun) rows(data []byte) ([]comparisonRow, error) {
	var summary struct {
		Intervals map[string]struct {
			Context   captureContext
			Paints    *float64 `json:"testcard_paints_per_second"`
			Fresh     *float64 `json:"median_fresh_frame_fps"`
			Presented *float64 `json:"median_present_fps"`
			Acquire   *float64 `json:"median_acquire_ms"`
			Release   *float64 `json:"median_release_ms"`
			Swap      *float64 `json:"median_swap_ms"`
			P95       *float64 `json:"median_fresh_interval_p95_ms"`
			Gap       *float64 `json:"fresh_interval_max_ms"`
		}
	}
	if err := json.Unmarshal(data, &summary); err != nil {
		return nil, err
	}
	var rows []comparisonRow
	var initial captureContext
	for _, stage := range captureIntervals {
		s := summary.Intervals[stage.name]
		c := s.Context
		if len(rows) == 0 {
			initial = c
		}
		if c != initial || c.Backend != "full-"+r.transfer() || c.WGCSystemDefault != r.system ||
			c.CPUCapFPS != 0 ||
			(c.Pacing != "timer" && c.Pacing != "vsync") || ((r.timer || r.cpu) && c.Pacing != "timer") {
			return nil, fmt.Errorf("unexpected capture path during %s / %s", r.name, stage.name)
		}
		for _, metric := range []*float64{s.Paints, s.Fresh, s.Presented, s.Acquire, s.Release, s.Swap} {
			if metric == nil || *metric < 0 {
				return nil, fmt.Errorf("incomplete measurements during %s / %s", r.name, stage.name)
			}
		}
		tenth := func(v float64) float64 { return math.Round(v*10) / 10 }
		rows = append(rows, comparisonRow{HDRWhite: c.HDRWhite, Run: r.name, Stage: stage.name, DisplayHz: c.RefreshHz, Pacing: c.Pacing, WgcUs: c.WGCIntervalUS,
			Paints: tenth(*s.Paints), Fresh: tenth(*s.Fresh), Presented: tenth(*s.Presented), AcquireMs: *s.Acquire, ReleaseMs: *s.Release, SwapMs: *s.Swap,
			P95ms: s.P95, MaxGapMs: s.Gap})
	}
	return rows, nil
}
