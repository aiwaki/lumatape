package app

import "time"

type pacingAction uint8

const (
	noChange pacingAction = iota
	testTimer
	keepTimer
	restoreSync
)

// Only the render thread touches this state. Compare two independent VSync
// windows to one timer window. The gap lets the previous schedule drain.
// A trial never changes the profile and is scoped to a continuous presentation.
type pacingTrial struct {
	next                    time.Time
	reference               frameRateMeasurement
	testing, retained, done bool
}

func (p *pacingTrial) reset() bool {
	restore := p.testing || p.retained
	*p = pacingTrial{}
	return restore
}

func (p *pacingTrial) observe(now time.Time, m *FrameMetrics) pacingAction {
	if p.done || now.Before(p.next) || m == nil {
		return noChange
	}
	initial := p.next.IsZero()
	p.next = now.Add(frameRateWindow + 300*time.Millisecond)
	if initial {
		return noChange
	}
	s := m.rates.measure(now)
	c := s.context
	valid := s.qualified && s.sampleSeconds >= 1.8 && c.Backend == "full-gpu" &&
		!c.WGCSystemDefault && c.RefreshHz > 1 && s.freshP95 > 0
	if p.testing {
		p.testing, p.done = false, true
		before := p.reference
		expected := before.context
		expected.Pacing = "timer"
		if valid && c == expected && s.freshFPS >= 1.10*before.freshFPS &&
			s.freshP95 <= before.freshP95+before.freshP95/10 {
			p.retained = true
			return keepTimer
		}
		return restoreSync
	}

	// A slow game, repeated WGC frames or a static scene alone cannot
	// establish a presentation bottleneck. Require significant driver waits.
	wait := s.release.sum + s.swap.sum
	if c.HDRWhite > 0 {
		// With the scRGB swap chain the previous Present can instead block
		// the next D3D texture acquisition.
		wait += s.acquire.sum
	}
	if !valid || c.Pacing != "vsync" || s.presentFPS >= .8*float64(c.RefreshHz) ||
		s.freshFPS < .8*s.presentFPS || wait < 400*s.sampleSeconds {
		p.reference = frameRateMeasurement{}
		return noChange
	}
	prev := p.reference
	p.reference = s
	if prev.context != c || now.Sub(prev.observedAt) > 3*time.Second {
		return noChange
	}
	// Beat the better throughput and tighter p95 of the two windows. A single
	// hitch just before the trial must not make the timer appear faster.
	p.reference.freshFPS = max(prev.freshFPS, s.freshFPS)
	p.reference.freshP95 = min(prev.freshP95, s.freshP95)
	p.testing = true
	return testTimer
}
