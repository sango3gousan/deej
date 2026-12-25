package deej

import "context"

type wirelessFrame struct {
	link            context.Context
	volume          [5]float32
	moved, switches byte
	mute            byte
	sync            bool
}

// Optional capability. Serial and non-Windows sessions stay volume-only.
type muteSession interface {
	Session
	muteID() string
	getMute() (bool, error)
	setMute(bool) error
}

type wirelessState struct {
	owned map[string]bool
	order [5]uint64
	seq   uint64
}

type wirelessTarget struct {
	muteSession
	channels byte
	latest   int
}

// Discover restarted apps even while the knobs are stationary. Never replay
// an OFF transition from a timer or act on a disconnected input.
func (m *sessionMap) pollMuted(event SliderMoveEvent) {
	m.deej.config.applyMu.Lock()
	defer m.deej.config.applyMu.Unlock()
	if event.Generation == m.deej.config.generation && event.Frame.link.Err() == nil {
		m.applyWireless(event.Frame, true)
	}
}

// Called under applyMu. Aggregate by endpoint/session instance before any
// writes so aliases and simultaneous switch changes cannot briefly unmute.
func (m *sessionMap) applyWireless(f *wirelessFrame, poll bool) {
	w := &m.wireless
	if w.owned == nil {
		w.owned = make(map[string]bool)
	}
	if poll || f.sync || f.switches != 0 {
		if m.refreshSessionsLocked(true) != nil {
			return
		}
	} else if err := m.refreshSessionsLocked(false); err != nil {
		return
	}

	targets := make(map[string]*wirelessTarget)
	for i := range f.volume {
		if !poll && f.moved&(1<<i) != 0 {
			w.seq++
			w.order[i] = w.seq
		}
		names, _ := m.deej.config.SliderMapping.get(i)
		for _, name := range names {
			for _, key := range m.resolveTarget(name) {
				sessions, _ := m.get(key)
				for _, session := range sessions {
					s, ok := session.(muteSession)
					if !ok {
						continue
					}
					id := s.muteID()
					if id == "" {
						continue
					}
					t := targets[id]
					if t == nil {
						t = &wirelessTarget{muteSession: s, latest: i}
						targets[id] = t
					}
					t.channels |= 1 << i
					if w.order[i] > w.order[t.latest] {
						t.latest = i
					}
				}
			}
		}
	}

	for id := range w.owned {
		if targets[id] == nil {
			delete(w.owned, id)
		}
	}
	for id, t := range targets {
		on := t.channels&f.mute != 0
		if f.link.Err() != nil {
			return
		}
		if poll {
			if !on {
				continue
			}
		} else if t.channels&(f.moved|f.switches) == 0 {
			continue
		}
		release := !poll && (f.sync || t.channels&f.switches != 0)
		if err := w.apply(f.link, id, t, on, release, f.volume[t.latest]); err != nil {
			m.logger.Warnw("Wireless audio update failed", "target", t.Key(), "error", err)
		}
	}
}

func (w *wirelessState) apply(link context.Context, id string, s muteSession, on, release bool, volume float32) error {
	muted, err := s.getMute()
	if err != nil {
		delete(w.owned, id)
		return err
	}
	if !muted {
		delete(w.owned, id)
	}
	if on {
		if muted {
			return nil
		}
		if err := s.setMute(true); err != nil {
			return err
		}
		w.owned[id] = true
		return nil
	}

	// A manual mute can coexist with knob changes. Only an explicit OFF
	// or a fresh sync may release a mute we successfully set ourselves.
	if err := s.SetVolume(volume); err != nil {
		return err
	}
	if !release || !w.owned[id] {
		return nil
	}
	delete(w.owned, id)
	stillMuted, err := s.getMute()
	if err != nil || !stillMuted {
		return err
	}
	if err := link.Err(); err != nil {
		return err
	}
	return s.setMute(false)
}
