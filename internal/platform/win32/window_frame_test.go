package win32

import (
	"math/rand"
	"testing"
)

func TestFrameOwnership(t *testing.T) {
	const seed = 20261230
	r := rand.New(rand.NewSource(seed))
	borderless := WindowFrame{Style: popup}
	for i := 0; i < 4096; i++ {
		style, ex := r.Uint32(), r.Uint32()
		original := frameBits(style, ex)
		s, e := borderless.merge(style, ex)
		if !original.Valid() || !frameBits(s, e).Applied() || !frameBits(s, e).Borderless() {
			t.Fatalf("seed=%d step=%d: frame flags", seed, i)
		}
		if (s^style)&^frameMask != 0 || (e^ex)&^edgeMask != 0 {
			t.Fatal("changed flags outside the frame")
		}
		// Visibility, topmost and other unrelated flags can change while playing.
		s ^= r.Uint32() &^ frameMask
		e ^= r.Uint32() &^ edgeMask
		newStyle, newEx := frameBits(s, e).Restoring(original).merge(s, e)
		if frameBits(newStyle, newEx) != original || (s^newStyle)&^frameMask != 0 || (e^newEx)&^edgeMask != 0 {
			t.Fatalf("seed=%d step=%d: restored unrelated style", seed, i)
		}
	}
	original := frameBits(0xcf0000, 0x100)
	for current, want := range map[WindowFrame]WindowFrame{
		{Style: popup, Extended: 0x200}:    {Style: original.Style, Extended: 0x200},
		{Style: 0xc00000}:                  {Style: 0xc00000, Extended: original.Extended},
		{Style: 0xc00000, Extended: 0x200}: {Style: 0xc00000, Extended: 0x200},
	} {
		if current.Restoring(original) != want || current.Borderless() {
			t.Errorf("overwrote a game style: %+v", current)
		}
	}
}
