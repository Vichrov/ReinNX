package main

import (
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	pb "lunar-tear/server/gen/proto"
	"slices"
)

// Validate an entire batch against the last committed player before invoking
// handlers which historically skipped missing rows and committed the remainder.
func (e *engine) checkInventory(v any) error {
	u := &e.db.u
	cat := e.holder.Get()
	invalid := func(msg string) error { return status.Error(codes.InvalidArgument, msg) }
	absent := func(msg string) error { return status.Error(codes.NotFound, msg) }
	locked := func(msg string) error { return status.Error(codes.FailedPrecondition, msg) }
	if lev, ok := v.(interface{ GetAddLevelCount() int32 }); ok && lev.GetAddLevelCount() <= 0 {
		return invalid("nonpositive level increment")
	}
	if use, ok := v.(interface{ GetMaterials() map[int32]int32 }); ok {
		if len(use.GetMaterials()) == 0 {
			return invalid("missing upgrade materials")
		}
		for id, n := range use.GetMaterials() {
			if id <= 0 || n <= 0 {
				return invalid("invalid material cost")
			}
			if u.Materials[id] < n {
				return locked("insufficient materials")
			}
		}
	}
	if c, ok := v.(interface{ GetUserCostumeUuid() string }); ok {
		row, ok := u.Costumes[c.GetUserCostumeUuid()]
		if !ok {
			return absent("costume not owned")
		}
		if _, ascend := v.(*pb.LimitBreakRequest); ascend && row.LimitBreakCount >= cat.GameConfig.CostumeLimitBreakAvailableCount {
			return locked("costume ascension limit reached")
		}
		if _, ok := cat.Costume.Costumes[row.CostumeId]; !ok {
			return absent("unknown costume")
		}
	}
	var target string
	if w, ok := v.(interface{ GetUserWeaponUuid() string }); ok {
		target = w.GetUserWeaponUuid()
		row, ok := u.Weapons[target]
		if !ok {
			return absent("weapon not owned")
		}
		switch v.(type) {
		case *pb.LimitBreakByWeaponRequest, *pb.LimitBreakByMaterialRequest:
			if row.LimitBreakCount >= cat.GameConfig.WeaponLimitBreakAvailableCount {
				return locked("weapon ascension limit reached")
			}
		}
		if _, ok := cat.Weapon.Weapons[row.WeaponId]; !ok {
			return absent("unknown weapon")
		}
	}
	var ids []string
	var destroy, parts bool
	switch req := v.(type) {
	case *pb.ReleasePanelRequest:
		if len(req.CharacterBoardPanelId) == 0 {
			return invalid("empty board selection")
		}
		return nil
	case *pb.CompanionEnhanceRequest:
		if _, ok := u.Companions[req.UserCompanionUuid]; !ok {
			return absent("companion not owned")
		}
		return nil
	case *pb.PartsEnhanceRequest:
		if _, ok := u.Parts[req.UserPartsUuid]; !ok {
			return absent("memoir not owned")
		}
		return nil
	case *pb.SellRequest:
		ids = req.UserWeaponUuid
		destroy = true
	case *pb.ProtectRequest:
		ids = req.UserWeaponUuid
	case *pb.UnprotectRequest:
		ids = req.UserWeaponUuid
	case *pb.EnhanceByWeaponRequest:
		ids = req.MaterialUserWeaponUuids
		destroy = true
	case *pb.LimitBreakByWeaponRequest:
		ids = req.MaterialUserWeaponUuids
		destroy = true
	case *pb.PartsProtectRequest:
		ids = req.UserPartsUuid
		parts = true
	case *pb.PartsUnprotectRequest:
		ids = req.UserPartsUuid
		parts = true
	case *pb.PartsSellRequest:
		ids = req.UserPartsUuid
		parts = true
		destroy = true
	default:
		return nil
	}
	if len(ids) == 0 {
		return invalid("empty equipment list")
	}
	seen := make(map[string]bool, len(ids))
	for _, id := range ids {
		if id == "" || id == target || seen[id] {
			return invalid("empty, duplicate or target equipment ID")
		}
		seen[id] = true
		if parts {
			part, ok := u.Parts[id]
			if !ok {
				return absent("memoir not owned")
			}
			if destroy && part.IsProtected {
				return locked("protected memoir")
			}
		} else {
			weapon, ok := u.Weapons[id]
			if !ok {
				return absent("weapon not owned")
			}
			if destroy {
				if weapon.IsProtected {
					return locked("protected weapon")
				}
				if _, ok := cat.Weapon.Weapons[weapon.WeaponId]; !ok {
					return absent("missing weapon master")
				}
			}
		}
	}
	if destroy {
		for _, deck := range u.Decks {
			for _, slot := range []string{deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03} {
				if slot == "" {
					continue
				}
				rows := u.DeckParts[slot]
				if !parts {
					if seen[u.DeckCharacters[slot].MainUserWeaponUuid] {
						return locked("weapon equipped")
					}
					rows = u.DeckSubWeapons[slot]
				}
				if slices.ContainsFunc(rows, func(id string) bool { return seen[id] }) {
					return locked("equipment used in deck")
				}
			}
		}
	}
	return nil
}
