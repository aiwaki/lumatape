package app

import (
	"testing"
	"time"
)

func TestOverlayOrderBoundedRepair(t *testing.T) {
	var g overlayOrder
	t0 := time.Unix(60, 0)
	if !g.check(t0, false) || g.check(t0.Add(time.Millisecond), false) ||
		!g.check(t0.Add(time.Millisecond), true) || !g.check(t0.Add(150*time.Millisecond), false) {
		t.Fatal("expected an immediate check on show and periodic checks while visible")
	}
	for i := 0; i < 10; i++ {
		now := t0.Add(time.Duration(i) * 250 * time.Millisecond)
		g.check(now, true)
		if g.allowRepair(now) != (i < 3) {
			t.Fatalf("unexpected repair at %d", i)
		}
	}
	if !g.allowRepair(t0.Add(5 * time.Second)) {
		t.Fatal("a later mode change needs a fresh budget")
	}
}
