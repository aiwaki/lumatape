package win32

import (
	"errors"
	"slices"
	"testing"
)

func TestHotkeysTransactional(t *testing.T) {
	var s hotkeySet
	active := map[int]keyChord{}
	blocked := keyChord{6, 48}
	reg := func(id int, c keyChord) error {
		if c == blocked {
			return errors.New("occupied")
		}
		for _, a := range active {
			if a == c {
				return errors.New("duplicate")
			}
		}
		active[id] = c
		return nil
	}
	unreg := func(id int) { delete(active, id) }
	a, b, c := keyChord{3, 120}, keyChord{3, 121}, keyChord{6, 57}
	if err := s.replace(a, b, reg, unreg); err != nil {
		t.Fatal(err)
	}
	emergencyID := s.bindings[1].id
	if err := s.replace(c, blocked, reg, unreg); err == nil {
		t.Fatal("expected conflict")
	}
	if len(active) != 2 || s.event(emergencyID) != 3 || active[emergencyID] != b {
		t.Fatal("working emergency lost")
	}
	if err := s.replace(b, a, reg, unreg); err != nil {
		t.Fatal(err)
	}
	if len(active) != 2 || s.event(emergencyID) != 2 {
		t.Fatal("swap should reuse registered chords")
	}
	if err := s.replace(b, a, reg, unreg); err != nil {
		t.Fatal(err)
	}
	if err := s.replace(a, a, reg, unreg); err == nil {
		t.Fatal("equal commands")
	}
}

func TestActionBatchStopWins(t *testing.T) {
	for _, in := range [][]int{{EventToggle, EventToggle}, {EventMenu, EventSettings}, {EventSettings, EventToggle}} {
		if !slices.Equal(ActionBatch(in), in) {
			t.Fatalf("dropped ordinary commands %v", in)
		}
		for i := 0; i <= len(in); i++ {
			batch := slices.Insert(slices.Clone(in), i, EventEmergency)
			if !slices.Equal(ActionBatch(batch), []int{EventEmergency}) {
				t.Fatalf("stop lost in %v", batch)
			}
			if !slices.Equal(ActionBatch(append(batch, EventQuit, EventToggle, EventEmergency)), []int{EventEmergency, EventQuit}) {
				t.Fatalf("quit lost in %v", batch)
			}
			if !slices.Equal(ActionBatch(slices.Insert(slices.Clone(in), i, EventQuit)), []int{EventQuit}) {
				t.Fatalf("quit lost in %v", in)
			}
		}
	}
}

func TestSessionEndRestoresWithoutDisarmingNextLogin(t *testing.T) {
	for _, test := range []struct{ events, want []int }{
		{[]int{EventSessionEnd, EventToggle}, []int{EventSessionEnd}},
		{[]int{EventToggle, EventQuit, EventSessionEnd}, []int{EventSessionEnd, EventQuit}},
		{[]int{EventSessionEnd, EventEmergency}, []int{EventEmergency}},
		{[]int{EventEmergency, EventSessionEnd, EventQuit}, []int{EventEmergency, EventQuit}},
	} {
		if got := ActionBatch(test.events); !slices.Equal(got, test.want) {
			t.Fatalf("events %v: got %v, want %v", test.events, got, test.want)
		}
	}
}
