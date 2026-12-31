package app

import (
	"testing"

	"github.com/aiwaki/lumatape/internal/config"
)

func TestDesktopToggleLikePower(t *testing.T) {
	c := config.Default()
	c.Enabled = false
	c.Capture.Transfer = config.TransferAuto
	c.Effects.Intensity = 0.3
	if got, err := toggleDraft(c, false, true, false); err == nil || got != c {
		t.Fatal("started on monitor")
	}
	if got, err := toggleDraft(c, false, false, false); err != nil || !got.Enabled || got.Mode != c.Mode || got.Effects != c.Effects {
		t.Fatal("changed CLI profile")
	}
	c.Target.Kind, c.Target.WindowTitle = "window", "game"
	c.Aspect.Enabled, c.Aspect.Method = true, "window"
	if got, err := toggleDraft(c, false, true, false); err == nil || got != c {
		t.Fatal("bound a stale title")
	}
	for _, pair := range [][2]string{{config.TransferAuto, "full"}, {config.TransferGPU, "overlay"}} {
		c.Capture.Transfer = pair[0]
		c.Capture.AllowWindowCapture = pair[0] == config.TransferAuto
		on, err := toggleDraft(c, false, true, true)
		want := c
		want.Mode, want.Enabled, want.Effects.Intensity = pair[1], true, 1
		if err != nil || on != want {
			t.Fatalf("%v: %v %+v", pair, err, on)
		}
		resumed, err := toggleDraft(on, true, true, true)
		if err != nil || resumed != on {
			t.Fatal("resume flipped to off")
		}
		off, err := toggleDraft(on, false, true, false)
		want.Enabled = false
		if err != nil || off != want {
			t.Fatal("toggle off must retain independent format even after close")
		}
	}
}

func TestDeferMissingCaptureOnlyForIdlePreferences(t *testing.T) {
	c := config.Default()
	c.Enabled, c.Mode, c.Target.Kind, c.Target.WindowTitle = false, "full", "window", "old"
	c.Capture.Transfer = config.TransferGPU
	next := c
	next.Capture.Transfer = config.TransferAuto
	plan, err := planTransition(c, next, true)
	if err != nil {
		t.Fatal(err)
	}
	if !deferMissingCapture(plan, c, next, true, false, false) {
		t.Fatal("cannot repair a stale GPU preference")
	}
	for mask := 1; mask < 256; mask++ {
		old, draft, p := c, next, plan
		old.Enabled = mask&1 != 0
		draft.Enabled = mask&2 != 0
		old.Aspect.Enabled = mask&4 != 0
		draft.Aspect.Enabled = mask&8 != 0
		p.Source = mask&16 != 0
		if deferMissingCapture(p, old, draft, mask&32 == 0, mask&64 != 0, mask&128 != 0) {
			t.Fatalf("bypassed preflight for mask %d", mask)
		}
	}
}

func TestShortcutPicksOnlyUnboundDesktopSource(t *testing.T) {
	for bits := 0; bits < 64; bits++ {
		c := config.Default()
		c.Enabled = bits&1 != 0
		if bits&2 != 0 {
			c.Target.Kind = "window"
			c.Target.WindowTitle = "closed game"
		}
		c.Aspect.Enabled = bits&4 != 0
		live, recovery, standalone := bits&8 != 0, bits&16 != 0, bits&32 != 0
		want := bits == 0 || bits == 2 || bits == 3
		if canPickForeground(c, !standalone, live, recovery) != want {
			t.Fatalf("unexpected shortcut policy for flags %06b", bits)
		}
	}
}
