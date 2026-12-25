//go:build !windows
// +build !windows

package deej

import "fmt"

func newBLEInput(*Deej) (sliderInput, error) {
	return nil, fmt.Errorf("BLE input requires Windows")
}
