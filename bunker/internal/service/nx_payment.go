package service

// Validate the full request before mutating the snapshot. NX callbacks
// cannot roll back a half-applied payment by returning early.
func nxPayUpgrade(materials, items, cost map[int32]int32, goldID, gold int32) bool {
	if gold < 0 || gold > items[goldID] {
		return false
	}
	for id, n := range cost {
		if id <= 0 || n <= 0 || materials[id] < n {
			return false
		}
	}
	for id, n := range cost {
		materials[id] -= n
	}
	if gold != 0 {
		items[goldID] -= gold
	}
	return true
}
