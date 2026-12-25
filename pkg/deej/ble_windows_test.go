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
	check := func(id int, value float32, gen uint64) {
		t.Helper()
		select {
		case e := <-ch:
			if e.SliderID != id || e.PercentValue != value || e.Generation != gen {
				t.Fatalf("unexpected event %+v", e)
			}
		case <-time.After(time.Second):
			t.Fatal("missing event", id)
		}
	}
	for i, v := range []float32{0, 256, 512, 768, 1023} {
		check(i, v/1023, 0)
	}
	check(0, 1.0/1023, 0)
	for i, v := range []float32{1, 256, 512, 768, 1023} {
		check(i, v/1023, 0)
	}
	d.config.generation++
	d.config.InvertSliders = true
	b.Reload()
	check(0, 1022.0/1023, 1)
	// Cancellation must also unblock a pending send to a busy session map.
	b.Stop()
	b.Stop()
	if attempt != 3 {
		t.Fatal(attempt)
	}
}
