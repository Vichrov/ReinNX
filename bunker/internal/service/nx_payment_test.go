package service

import "testing"

func TestNXPaymentAtomic(t *testing.T) {
	materials := map[int32]int32{10: 5, 20: 1}
	items := map[int32]int32{1: 50}
	for _, tc := range []struct {
		cost map[int32]int32
		gold int32
	}{
		{map[int32]int32{10: 2, 20: 2}, 40},
		{map[int32]int32{10: 2, 20: 1}, 51},
		{map[int32]int32{10: -2}, 5},
		{map[int32]int32{10: 1}, -5},
	} {
		if nxPayUpgrade(materials, items, tc.cost, 1, tc.gold) || materials[10] != 5 || materials[20] != 1 || items[1] != 50 {
			t.Fatal("partial or negative charge")
		}
	}
	if !nxPayUpgrade(materials, items, map[int32]int32{10: 5, 20: 1}, 1, 50) || materials[10] != 0 || materials[20] != 0 || items[1] != 0 {
		t.Fatal("exact purchase")
	}
}
