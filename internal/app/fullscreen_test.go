package app

import (
	"encoding/json"
	"os"
	"path/filepath"
	"reflect"
	"testing"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/control"
	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

type fakeFullscreen struct {
	*durableWindowFake
	keepFrame bool
}

func (f *fakeFullscreen) ResizeClient(r geometry.Rect) error {
	err := f.durableWindowFake.ResizeClient(r)
	if !f.keepFrame {
		f.outer = r
	}
	return err
}

func TestWindowCleanupRetryNeverRestoresAgain(t *testing.T) {
	for _, fullscreen := range []bool{false, true} {
		for _, stage := range []string{"prepare", "commit", "restore"} {
			t.Run(stage, func(t *testing.T) {
				f := &fakeFullscreen{durableWindowFake: &durableWindowFake{fakeWindowMutation: freshWindowMutation()}}
				f.clearErr = true
				f.prepareErr, f.commitErr = stage == "prepare", stage == "commit"
				tx, err := beginGeometryTransaction(f, geometry.Rect{W: 960, H: 720}, fullscreen)
				if stage == "restore" {
					if err != nil {
						t.Fatal(err)
					}
					err = tx.Restore()
				}
				if err == nil || tx == nil || !tx.active || !tx.recoveryOnly {
					t.Fatal("lost pending cleanup")
				}
				f.outer.X += 77
				external, restores := f.outer, f.restores
				if err = tx.Restore(); err == nil || !tx.active {
					t.Fatal("cleanup failure was forgotten")
				}
				f.clearErr = false
				if err = tx.Restore(); err != nil || tx.active || !f.cleared || f.outer != external || f.restores != restores {
					t.Fatalf("cleanup retry replayed geometry, fullscreen=%t: %+v %v", fullscreen, tx, err)
				}
			})
		}
	}
}

func TestFullscreenTransaction(t *testing.T) {
	screen := geometry.Rect{X: -3440, Y: -420, W: 3440, H: 1440}
	for _, stage := range []string{"prepare", "resize", "reject-client", "keep-frame", "bounds", "client", "commit", "rollback", "ok"} {
		t.Run(stage, func(t *testing.T) {
			f := &fakeFullscreen{durableWindowFake: &durableWindowFake{fakeWindowMutation: freshWindowMutation()}}
			original := f.outer
			f.prepareErr, f.resizeErr, f.refuse, f.keepFrame = stage == "prepare", stage == "resize", stage == "reject-client", stage == "keep-frame"
			f.boundsErr, f.clientErr, f.commitErr, f.restoreErr = stage == "bounds", stage == "client", stage == "commit" || stage == "rollback", stage == "rollback"
			tx, err := beginGeometryTransaction(f, screen, true)
			if stage == "ok" {
				if err != nil || tx == nil || !f.committed || tx.appliedClient != screen || tx.formatActive(geometry.Rect{W: 960, H: 720}) {
					t.Fatalf("bad fullscreen transaction %+v %v", tx, err)
				}
			} else if err == nil {
				t.Fatal("failed operation reported success")
			}
			if stage == "prepare" && (f.mutations != 0 || f.restores != 0) {
				t.Fatal("mutated before prepare")
			}
			if stage == "rollback" {
				if tx == nil || !tx.recoveryOnly || f.cleared {
					t.Fatal("discarded unresolved recovery")
				}
				f.restoreErr = false
			} else if stage != "ok" && tx != nil {
				t.Fatal("leaked transaction")
			}
			if err := tx.Restore(); err != nil {
				t.Fatal(err)
			}
			restores := f.restores
			if err := tx.Restore(); err != nil || restores != f.restores || !f.cleared || f.outer != original {
				t.Fatal("restore did not finish cleanly")
			}
		})
	}
}

func TestFullscreenJournalAndPlacement(t *testing.T) {
	path := filepath.Join(t.TempDir(), "window.json")
	tok := recoveryFixture()
	if err := writeWindowRecovery(path, tok); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	var fields map[string]any
	if err := json.Unmarshal(data, &fields); err != nil || len(fields) != 9 {
		t.Fatalf("v1 journal changed: %v %v", fields, err)
	}
	tok.Version, tok.FrameStyle, tok.FrameExtended = 2, 0xcf0000, 0x100
	tok.Client = geometry.Rect{X: -3440, Y: -420, W: 3440, H: 1440}
	tok.Placement.ShowCommand = 3
	frame := win32.WindowFrame{Style: 0x80000000}
	current := recoveryPlacement{ShowCommand: 1, Normal: tok.Placement.Normal}
	if !tok.restoreFullscreenPlacement(tok.Original, current, tok.originalFrame(), false) {
		t.Fatal("interrupted unmaximize lost")
	}
	for _, applied := range []bool{false, true} {
		tok.Applied = applied
		if applied {
			tok.AppliedNormal = &[4]int32{-3440, -420, 0, 1020}
		}
		if err := writeWindowRecovery(path, tok); err != nil {
			t.Fatal(err)
		}
		got, err := readWindowRecovery(path)
		if err != nil || !reflect.DeepEqual(got, tok) {
			t.Fatalf("journal round trip: %+v %v", got, err)
		}
	}
	current.Normal = *tok.AppliedNormal
	for _, show := range []uint32{1, 2} {
		current.ShowCommand = show
		outer := tok.Client
		if show == 2 {
			outer.X = -32000
		}
		if !tok.restoreFullscreenPlacement(outer, current, frame, false) {
			t.Fatal("lost placement ownership")
		}
		moved := current
		moved.Normal[0]++
		if tok.restoreFullscreenPlacement(outer, moved, frame, false) {
			t.Fatal("overrode external move")
		}
		if tok.restoreFullscreenPlacement(outer, current, win32.WindowFrame{Style: 0xc00000}, false) {
			t.Fatal("overrode game frame")
		}
	}
	for i, damage := range []func(*windowRecoveryToken){
		func(w *windowRecoveryToken) { w.FrameExtended |= 8 },
		func(w *windowRecoveryToken) { w.FrameStyle |= 0x10000000 },
		func(w *windowRecoveryToken) { w.Placement.ShowCommand = 2 },
		func(w *windowRecoveryToken) { w.AppliedNormal = nil },
		func(w *windowRecoveryToken) { w.Placement.Normal = [4]int32{} },
		func(w *windowRecoveryToken) { w.Version = 1 },
	} {
		bad := tok
		damage(&bad)
		if bad.validate() == nil {
			t.Fatalf("bad journal %d accepted", i)
		}
	}
}

func TestFullscreenRequiresCurrentSnapshot(t *testing.T) {
	var barrier emergencyBarrier
	cfg := config.Default()
	cfg.Target.Kind, cfg.Target.WindowTitle = "window", "test"
	raw, err := json.Marshal(cfg)
	if err != nil {
		t.Fatal(err)
	}
	seq := barrier.sequence
	for _, enable := range []bool{true, false} {
		id := control.WindowSource{ID: "window:0x1234:234:10001", HWND: "0x1234", PID: 234, ProcessCreated: "10001"}
		p := control.ApplyPayload{ExpectedEmergencySequence: &seq, FullscreenWindow: &enable, Config: raw, ExpectedConfig: raw, Source: &id}
		if fail := barrier.checkApply(p, cfg); fail != nil {
			t.Fatal(fail)
		}
		for i, breakRequest := range []func(*control.ApplyPayload){
			func(r *control.ApplyPayload) { r.ExpectedConfig = nil },
			func(r *control.ApplyPayload) { r.Source = nil },
			func(r *control.ApplyPayload) { r.Source.ID = "" },
			func(r *control.ApplyPayload) { r.Source.ProcessCreated = "" },
			func(r *control.ApplyPayload) { r.ReapplyWindowFormat = true },
			func(r *control.ApplyPayload) { r.ExpectedEmergencySequence = nil },
		} {
			bad, copyID := p, id
			bad.Source = &copyID
			breakRequest(&bad)
			if barrier.checkApply(bad, cfg) == nil {
				t.Fatalf("accepted stale or incomplete request %d", i)
			}
		}
	}
}
