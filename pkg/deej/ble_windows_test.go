package deej

import (
	"context"
	"encoding/hex"
	"io"
	"io/ioutil"
	"strings"
	"testing"
	"time"
)

func bleExample(t *testing.T) []byte {
	t.Helper()
	raw, err := ioutil.ReadFile("../../testdata/ble-v1.hex")
	if err != nil {
		t.Fatal(err)
	}
	data, err := hex.DecodeString(strings.Join(strings.Fields(string(raw)), ""))
	if err != nil {
		t.Fatal(err)
	}
	return data
}

func TestBLEFrame(t *testing.T) {
	data := bleExample(t)
	s, ok := decodeBLE(data)
	if !ok || s.volume != [5]uint16{0, 256, 512, 768, 1023} || s.mute != 5 || s.battery != 255 {
		t.Fatal(s)
	}
	for _, bad := range [][]byte{nil, data[:11], append(data, 0)} {
		if _, ok := decodeBLE(bad); ok {
			t.Fatal("accepted wrong length")
		}
	}
	for _, pos := range []int{1, 3, 5, 7, 9, 10, 11} {
		bad := append([]byte(nil), data...)
		bad[pos] = 101
		if _, ok := decodeBLE(bad); ok {
			t.Fatal("accepted bad field", pos)
		}
	}
	data[10], data[11] = 31, 100
	if _, ok := decodeBLE(data); !ok {
		t.Fatal("rejected maximum values")
	}
}

func TestBLEReconnect(t *testing.T) {
	d := inputFixture(t, "input: ble\nble_address: ABCDEF012345\n")
	data := bleExample(t)
	b := &bleInput{logger: d.logger, config: d.config, retry: time.Millisecond}
	attempt := 0
	b.connect = func(ctx context.Context, address string, send func([]byte)) error {
		attempt++
		send(data)
		if attempt == 1 {
			send(data)
			send(data[:11])
			data[11] = 50
			send(data)
			data[10] = 0
			send(data)
			data[0] = 1
			send(data)
			return io.EOF
		}
		<-ctx.Done()
		return ctx.Err()
	}
	ch := b.SubscribeToSliderMoveEvents()
	b.Start()
	defer b.Stop()
	check := func(moved, mute, switches byte, first float32, gen uint64) *wirelessFrame {
		t.Helper()
		select {
		case e := <-ch:
			f := e.Frame
			if f == nil || f.moved != moved || f.mute != mute || f.switches != switches ||
				f.volume[0] != first || e.Generation != gen {
				t.Fatalf("unexpected frame %+v", f)
			}
			return f
		case <-time.After(time.Second):
			t.Fatal("missing frame")
			return nil
		}
	}
	initial := check(31, 5, 5, 0, 0)
	if !initial.sync || initial.volume != [5]float32{0, 256.0 / 1023, 512.0 / 1023, 768.0 / 1023, 1} {
		t.Fatal(initial)
	}
	check(0, 0, 5, 0, 0)
	check(1, 0, 0, 1.0/1023, 0)
	if !check(31, 0, 0, 1.0/1023, 0).sync || initial.link.Err() == nil {
		t.Fatal("expected a fresh link")
	}
	d.config.generation++
	d.config.InvertSliders = true
	b.Reload()
	check(31, 0, 0, 1022.0/1023, 1)
	// Cancellation must also unblock a pending send to a busy session map.
	b.Stop()
	b.Stop()
	if attempt != 3 {
		t.Fatal(attempt)
	}
}
