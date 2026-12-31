package app

import "time"

// A game may raise its fullscreen window after the first Present or on a
// mode change. Repair occasional changes without racing a game that insists
// on being on top. An ordinary frame never moves a window.
type overlayOrder struct {
	nextCheck, firstRepair time.Time
	repairs                int
}

func (o *overlayOrder) check(now time.Time, shown bool) bool {
	if !shown && now.Before(o.nextCheck) {
		return false
	}
	o.nextCheck = now.Add(125 * time.Millisecond)
	return true
}

func (o *overlayOrder) allowRepair(now time.Time) bool {
	if o.firstRepair.IsZero() || now.Sub(o.firstRepair) >= 5*time.Second {
		o.firstRepair, o.repairs = now, 0
	}
	if o.repairs >= 3 {
		return false
	}
	o.repairs++
	return true
}
