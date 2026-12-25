package deej

import (
	"context"
	"errors"
	"testing"
)

type fakeAudio struct {
	reloadSession
	id, calls   string
	muted, fail bool
}

func (s *fakeAudio) muteID() string         { return s.id }
func (s *fakeAudio) getMute() (bool, error) { return s.muted, nil }
func (s *fakeAudio) setMute(on bool) error {
	s.muted = on
	if on {
		s.calls += "+"
	} else {
		s.calls += "-"
	}
	return nil
}
func (s *fakeAudio) SetVolume(v float32) error {
	s.calls += "v"
	if s.fail {
		return errors.New("volume failed")
	}
	s.volume = v
	return nil
}

type audioList []Session

func (a *audioList) GetAllSessions() ([]Session, error) { return *a, nil }
func (a *audioList) Release() error                     { return nil }

func wirelessFixture(t *testing.T, list *audioList) *sessionMap {
	t.Helper()
	d := inputFixture(t, "input: ble\nble_address: ABCDEF012345\nslider_mapping:\n  0: [music.exe, chat.exe]\n  1: music.exe\n")
	m, err := newSessionMap(d, d.logger, list)
	if err != nil {
		t.Fatal(err)
	}
	return m
}

func TestWirelessSwitchHandoff(t *testing.T) {
	a := &fakeAudio{id: "music"}
	b := &fakeAudio{id: "chat", muted: true}
	a.key, b.key = "music.exe", "chat.exe"
	m := wirelessFixture(t, &audioList{a, b})
	send := func(f wirelessFrame) {
		f.link = context.Background()
		m.handleSliderMoveEvent(SliderMoveEvent{Frame: &f})
	}
	send(wirelessFrame{sync: true, moved: 31})
	send(wirelessFrame{mute: 1, switches: 1})
	send(wirelessFrame{mute: 2, switches: 3})
	send(wirelessFrame{mute: 2, moved: 1, volume: [5]float32{0.4}})
	if a.calls != "v+" || !a.muted || !b.muted {
		t.Fatal(a, b)
	}
	send(wirelessFrame{switches: 2, volume: [5]float32{0.4, 0.8}})
	if a.calls != "v+v-" || a.volume != 0.4 || a.muted || !b.muted || b.calls != "vvv" {
		t.Fatal(a, b)
	}
}

func TestWirelessRestartAndDisconnect(t *testing.T) {
	old := &fakeAudio{id: "old"}
	old.key = "music.exe"
	list := audioList{old}
	m := wirelessFixture(t, &list)
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	e := SliderMoveEvent{Frame: &wirelessFrame{link: ctx, sync: true, moved: 31, mute: 1}}
	m.handleSliderMoveEvent(e)
	next := &fakeAudio{id: "new", muted: true}
	other := &fakeAudio{id: "other"}
	next.key, other.key = old.key, old.key
	list = audioList{next, other}
	m.pollMuted(e)
	if !other.muted || next.calls != "" || old.calls != "+" {
		t.Fatal(old, next, other)
	}
	cancel()
	other.muted = false
	m.pollMuted(e)
	if other.muted || other.calls != "+" {
		t.Fatal("disconnected poll changed audio")
	}
	other.muted = true
	other.fail = true
	m.handleSliderMoveEvent(SliderMoveEvent{Frame: &wirelessFrame{link: context.Background(), sync: true, moved: 31}})
	if !next.muted || next.calls != "v" || !other.muted || other.calls != "+v" {
		t.Fatal(next, other)
	}
}

func TestWirelessExternalChange(t *testing.T) {
	s := &fakeAudio{id: "s"}
	w := wirelessState{owned: make(map[string]bool)}
	ctx := context.Background()
	w.apply(ctx, s.id, s, true, false, 0)
	s.muted = false
	w.apply(ctx, s.id, s, false, true, 0.2)
	s.muted = true
	w.apply(ctx, s.id, s, false, true, 0.3)
	if !s.muted || s.calls != "+vv" {
		t.Fatal(s)
	}
}
