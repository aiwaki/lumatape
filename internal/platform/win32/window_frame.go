package win32

// Only the non-client flags we change. Never replay visibility, focus,
// topmost, capture or input flags from a journal.
type WindowFrame struct{ Style, Extended uint32 }

const (
	popup     = 0x80000000
	frameMask = popup | 0x00cf0000 // WS_POPUP | WS_OVERLAPPEDWINDOW
	edgeMask  = 0x00020301         // WS_EX_STATICEDGE, CLIENTEDGE, WINDOWEDGE, DLGMODALFRAME
)

func frameBits(style, ex uint32) WindowFrame {
	return WindowFrame{style & frameMask, ex & edgeMask}
}

func (f WindowFrame) Valid() bool { return f == frameBits(f.Style, f.Extended) }

func (f WindowFrame) Borderless() bool {
	return f.Style&(0x00c00000|0x00040000) == 0 && f.Extended == 0
}

func (f WindowFrame) merge(style, ex uint32) (uint32, uint32) {
	return style&^frameMask | f.Style&frameMask, ex&^edgeMask | f.Extended&edgeMask
}

func (f WindowFrame) Restoring(original WindowFrame) WindowFrame {
	if f.Style == popup {
		f.Style = original.Style
	}
	if f.Extended == 0 {
		f.Extended = original.Extended
	}
	return f
}
func (f WindowFrame) Applied() bool { return f == WindowFrame{Style: popup} }
