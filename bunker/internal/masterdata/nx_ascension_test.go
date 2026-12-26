package masterdata

import "testing"

func TestNXWeaponCost(t *testing.T) {
	c := WeaponCatalog{
		Weapons:                     map[int32]EntityMWeapon{1: {WeaponId: 1, RarityType: 3}},
		SeedWeaponIdByWeaponId:      map[int32]int32{2: 1},
		LimitBreakMaterialsByRarity: map[int32][]EntityMWeaponRarityLimitBreakMaterialGroup{3: {{MaterialId: 10, Count: 1}, {MaterialId: 12, Count: 1}}},
		LimitBreakMaterialsByGroup:  map[int32][]EntityMWeaponSpecificLimitBreakMaterialGroup{4: {{MaterialId: 11, Count: 10}}},
	}
	w := EntityMWeapon{WeaponId: 2, RarityType: 4}
	if n, ok := c.AscensionSteps(w, 0, map[int32]int32{10: 1, 12: 2}); !ok || n != 3 {
		t.Fatal("seed rarity")
	}
	w.WeaponSpecificLimitBreakMaterialGroupId = 4
	for _, bad := range []map[int32]int32{nil, {11: 9}, {11: -10}, {10: 1}, {11: 10, 10: 1}} {
		if _, ok := c.AscensionSteps(w, 0, bad); ok {
			t.Fatal("accepted", bad)
		}
	}
	if n, ok := c.AscensionSteps(w, 0, map[int32]int32{11: 20}); !ok || n != 2 {
		t.Fatal("Blackhorn")
	}
}

func TestNXCostumeCost(t *testing.T) {
	c := CostumeCatalog{
		LimitBreakRarityGroupByRarity:    map[int32]int32{4: 40},
		LimitBreakMaterialsByRarityGroup: map[int32][]EntityMCostumeLimitBreakMaterialRarityGroup{40: {{MaterialId: 100, Count: 10}}},
		LimitBreakMaterialsByGroup:       map[int32][]EntityMCostumeLimitBreakMaterialGroup{5: {{MaterialId: 101, Count: 10}}},
	}
	outfit := EntityMCostume{RarityType: 4, CostumeLimitBreakMaterialGroupId: 5}
	if !c.MatchesLimitBreakMaterial(outfit, 100, 10) || !c.MatchesLimitBreakMaterial(outfit, 101, 10) || c.MatchesLimitBreakMaterial(outfit, 101, 5) || c.MatchesLimitBreakMaterial(outfit, 102, 10) {
		t.Fatal("costume payment")
	}
}
