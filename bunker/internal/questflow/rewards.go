package questflow

import (
	"fmt"
	"log"
	"strconv"
	"strings"

	"lunar-tear/server/internal/campaign"
	"lunar-tear/server/internal/gameutil"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
)

func (h *QuestHandler) isQuestCleared(user *store.UserState, questId int32) bool {
	quest, ok := user.Quests[questId]
	if !ok {
		return false
	}
	return quest.QuestStateType == model.UserQuestStateTypeCleared
}

func appendMissionRewards(dst []RewardGrant, src []masterdata.EntityMQuestMissionReward) []RewardGrant {
	for _, r := range src {
		dst = append(dst, RewardGrant{
			PossessionType: model.PossessionType(r.PossessionType),
			PossessionId:   r.PossessionId,
			Count:          r.Count,
		})
	}
	return dst
}

func (h *QuestHandler) firstClearRewardGroupId(user *store.UserState, questDef masterdata.EntityMQuest) int32 {
	rewardGroupId := questDef.QuestFirstClearRewardGroupId
	for _, switchRow := range h.FirstClearRewardSwitchesByQuestId[questDef.QuestId] {
		if h.isQuestCleared(user, switchRow.SwitchConditionClearQuestId) {
			rewardGroupId = switchRow.QuestFirstClearRewardGroupId
			break
		}
	}
	return rewardGroupId
}

// evaluateFinishOutcome works out a winning finish's rewards. isReplay is a
// main quest replay-flow run (event, extra and subjugation battles pass false).
func (h *QuestHandler) evaluateFinishOutcome(user *store.UserState, questId int32, target campaign.QuestTarget, isReplay bool, nowMillis int64) FinishOutcome {
	outcome := FinishOutcome{}
	questState, ok := user.Quests[questId]
	if !ok {
		panic(fmt.Sprintf("unknown questId=%d for evaluateFinishOutcome", questId))
	}
	questDef, ok := h.QuestById[questId]
	if !ok {
		panic(fmt.Sprintf("unknown questId=%d for evaluateFinishOutcome", questId))
	}

	if !questState.IsRewardGranted && !isReplay {
		rewardGroupId := h.firstClearRewardGroupId(user, questDef)
		for _, reward := range h.FirstClearRewardsByGroupId[rewardGroupId] {
			outcome.FirstClearRewards = append(outcome.FirstClearRewards, RewardGrant{
				PossessionType: model.PossessionType(reward.PossessionType),
				PossessionId:   reward.PossessionId,
				Count:          reward.Count,
			})
		}
	}

	if isReplay && questDef.QuestReplayFlowRewardGroupId > 0 {
		for _, reward := range h.ReplayFlowRewardsByGroupId[questDef.QuestReplayFlowRewardGroupId] {
			outcome.ReplayFlowFirstClearRewards = append(outcome.ReplayFlowFirstClearRewards, RewardGrant{
				PossessionType: model.PossessionType(reward.PossessionType),
				PossessionId:   reward.PossessionId,
				Count:          reward.Count,
			})
		}
	}

	// Reference IUserQuestMissionTable has no rows for replay-variant ids
	// (30000+): missions are not judged on a replay-flow run. Any other win,
	// first clear or not, judges the missions still open.
	if !isReplay {
		h.judgeQuestMissions(user, questId, &outcome)
	}

	outcome.DropRewards = h.computeDropRewards(user, questDef, target, nowMillis)
	return outcome
}

var autoSaleRarityTiers = map[int32]bool{10: true, 20: true, 30: true, 40: true, 50: true}

// The quest confirmation menu saves rarity codes under key 1 and zero-based
// Sub No. choices under key 2. The rolled memoir's rank ranges from 1 to 5.
func parseAutoSaleRules(settings map[int32]store.AutoSaleSettingState) (raritySet, rankSet map[int32]bool) {
	const raritySetting, subNumberSetting = 1, 2
	raritySet = make(map[int32]bool)
	rankSet = make(map[int32]bool)
	for _, key := range []int32{raritySetting, subNumberSetting} {
		for field := range strings.SplitSeq(settings[key].PossessionAutoSaleItemValue, ",") {
			n, err := strconv.ParseInt(strings.TrimSpace(field), 10, 32)
			if err != nil {
				continue
			}
			value := int32(n)
			switch key {
			case raritySetting:
				if autoSaleRarityTiers[value] {
					raritySet[value] = true
				}
			case subNumberSetting:
				if value >= 0 && value < 5 {
					rankSet[value+1] = true
				}
			}
		}
	}
	return raritySet, rankSet
}

func (h *QuestHandler) grantDropRewards(user *store.UserState, drops []RewardGrant, raritySet, rankSet map[int32]bool, nowMillis int64) []RewardGrant {
	if len(drops) == 0 {
		return drops
	}
	receipts := make([]RewardGrant, 0, len(drops))
	for _, drop := range drops {
		if drop.PossessionType != model.PossessionTypeParts && drop.PossessionType != model.PossessionTypePartsEnhanced {
			h.applyRewardPossession(user, drop.PossessionType, drop.PossessionId, drop.Count, nowMillis)
			receipts = append(receipts, drop)
			continue
		}

		// A boosted drop rolls each memoir independently. Group consecutive
		// identical receipts within this drop, keeping the actual ID of each sale.
		first := len(receipts)
		for range max(drop.Count, 1) {
			id, sold := h.Granter.GrantOrSellPartsDrop(user, drop.PossessionId, raritySet, rankSet, nowMillis)
			item := drop
			item.Count = 1
			item.IsAutoSale = sold
			if sold {
				item.PossessionId = id
			}
			if last := len(receipts) - 1; last >= first && receipts[last].IsAutoSale == sold && receipts[last].PossessionId == item.PossessionId {
				receipts[last].Count++
			} else {
				receipts = append(receipts, item)
			}
		}
	}
	return receipts
}

func (h *QuestHandler) computeDropRewards(user *store.UserState, questDef masterdata.EntityMQuest, target campaign.QuestTarget, nowMillis int64) []RewardGrant {
	var drops []RewardGrant
	var dropRate campaign.DropRateMul
	if h.Campaigns != nil {
		dropRate = h.Campaigns.QuestDropRate(target, h.campaignFilter(user, nowMillis))
	}
	pickups := h.pickupDrops(questDef, target, dropRate) // Bunker: an earlier run's own (bunker_event_runs.go)
	boost := h.dropBoostFor(user, target, nowMillis)     // Bunker: drop rate bonuses (bunker_drop_boost.go)
	drops = append(drops, pickups...)
	drops = append(drops, slabDrops(target, dropRate.Apply, randInt64n)...)
	drops = append(drops, chapterMemoirDrops(questDef.QuestId, dropRate.Apply)...)
	listed := listedDropsFor(questDef.QuestId, pickups, drops, dropRate.Apply, randInt64n, boost) // Bunker: what the game lists but doesn't show (bunker_listed_drops.go)
	drops = append(boostCounts(drops, boost, randInt64n), listed...)
	drops = h.appendBonusDrops(user, drops, target, nowMillis)
	return modScaleDrops(spendableMedals(h.applyImportantItemDropCounts(user, drops, target, nowMillis, randInt64n)), target)
}

func (h *QuestHandler) applyExpRewards(user *store.UserState, questId int32, nowMillis int64) {
	questDef, ok := h.QuestById[questId]
	if !ok {
		return
	}

	oldLevel := user.Status.Level
	user.Status.Exp += modScaleExp(questDef.UserExp)
	user.Status.Level, user.Status.Exp = playerLevel(oldLevel, user.Status.Exp, h.UserExpThresholds)
	log.Printf("[applyExpRewards] questId=%d user: +%d exp -> total=%d level=%d", questId, modScaleExp(questDef.UserExp), user.Status.Exp, user.Status.Level)

	if user.Status.Level > oldLevel {
		// A level-up fills stamina to the new maximum; stamina already
		// above it is kept.
		if maxStamina, ok := h.MaxStaminaByLevel[user.Status.Level]; ok && user.Status.StaminaMilliValue < maxStamina*1000 {
			store.ReplenishStamina(user, maxStamina*1000, nowMillis)
		}
	}

	if h.RentalQuestIds[questId] {
		log.Printf("[applyExpRewards] questId=%d skipping character/costume exp (rental deck)", questId)
		return
	}

	if questDef.CharacterExp == 0 && questDef.CostumeExp == 0 {
		return
	}

	deckCostumeUuids, deckCharacterIds := h.resolveDeckUnits(user, questId)
	if deckCostumeUuids == nil {
		log.Printf("[applyExpRewards] questId=%d skipping character/costume exp (deck not resolved)", questId)
		return
	}

	if questDef.CharacterExp != 0 {
		for id := range deckCharacterIds {
			row := user.Characters[id]
			exp := withPermil(modScaleExp(questDef.CharacterExp), h.characterExpBonusPermil(questDef, id, nowMillis)) // Bunker: quest bonus EXP (bunker_exp_bonus.go)
			row.Exp += exp
			row.Level, row.Exp = gameutil.LevelAndCap(row.Exp, h.CharacterExpThresholds)
			user.Characters[id] = row
			log.Printf("[applyExpRewards] questId=%d character=%d: +%d exp -> total=%d level=%d", questId, id, exp, row.Exp, row.Level)
		}
	}

	if questDef.CostumeExp != 0 {
		costumeExp := withPermil(modScaleExp(questDef.CostumeExp), h.mainChapterCollectionPermil(user, questId, masterdata.CollectionBonusCostumeExp, nowMillis)) // Bunker: costume collection bonus (bunker_collection_bonus.go)
		for key := range deckCostumeUuids {
			row := user.Costumes[key]
			cm, ok := h.CostumeById[row.CostumeId]
			if !ok {
				continue
			}
			var maxLevel int32
			if maxLevelFunc, hasMax := h.CostumeMaxLevelByRarity[cm.RarityType]; hasMax {
				maxLevel = maxLevelFunc.Evaluate(row.LimitBreakCount) +
					h.CharacterRebirth.CostumeLevelLimitUp(cm.CharacterId, user.CharacterRebirths[cm.CharacterId].RebirthCount)
				if row.Level >= maxLevel {
					log.Printf("[applyExpRewards] questId=%d costume=%d (key=%s): at max level %d, skipping", questId, row.CostumeId, key, row.Level)
					continue
				}
			}
			row.Exp += costumeExp
			if thresholds, ok := h.CostumeExpByRarity[cm.RarityType]; ok {
				row.Level, row.Exp = gameutil.ApplyExpWithMaxLevel(row.Exp, thresholds, maxLevel)
			}
			user.Costumes[key] = row
			log.Printf("[applyExpRewards] questId=%d costume=%d (key=%s): +%d exp -> total=%d level=%d", questId, row.CostumeId, key, costumeExp, row.Exp, row.Level)
		}
	}
}

func (h *QuestHandler) resolveDeckUnits(user *store.UserState, questId int32) (costumeUuids map[string]bool, characterIds map[int32]bool) {
	dn := user.Quests[questId].UserDeckNumber
	if dn == 0 {
		return nil, nil
	}
	deck, ok := user.Decks[store.DeckKey{DeckType: model.DeckTypeQuest, UserDeckNumber: dn}]
	if !ok {
		return nil, nil
	}

	costumeUuids = make(map[string]bool)
	characterIds = make(map[int32]bool)
	for _, dcUuid := range []string{deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03} {
		if dcUuid == "" {
			continue
		}
		dc, ok := user.DeckCharacters[dcUuid]
		if !ok || dc.UserCostumeUuid == "" {
			continue
		}
		costumeUuids[dc.UserCostumeUuid] = true
		if costume, ok := user.Costumes[dc.UserCostumeUuid]; ok {
			if cm, ok := h.CostumeById[costume.CostumeId]; ok {
				characterIds[cm.CharacterId] = true
			}
		}
	}

	if len(costumeUuids) == 0 {
		return nil, nil
	}
	return costumeUuids, characterIds
}

func (h *QuestHandler) applyExpAndGoldRewards(user *store.UserState, questId int32, nowMillis int64) {
	questDef, ok := h.QuestById[questId]
	if !ok {
		return
	}

	h.applyExpRewards(user, questId, nowMillis)

	if questDef.Gold != 0 {
		gold := withPermil(modScaleGold(questDef.Gold), h.mainChapterCollectionPermil(user, questId, masterdata.CollectionBonusGold, nowMillis)) // Bunker: costume collection bonus (bunker_collection_bonus.go)
		user.ConsumableItems[h.Config.ConsumableItemIdForGold] += gold
		log.Printf("[applyQuestRewards] questId=%d gold: +%d -> total=%d", questId, gold, user.ConsumableItems[h.Config.ConsumableItemIdForGold])
	}
}

func (h *QuestHandler) applyFirstClearItemRewards(user *store.UserState, questId int32, nowMillis int64) {
	questDef, ok := h.QuestById[questId]
	if !ok {
		return
	}
	rewardGroupId := h.firstClearRewardGroupId(user, questDef)
	for _, reward := range h.FirstClearRewardsByGroupId[rewardGroupId] {
		h.grantFirstClearReward(user, model.PossessionType(reward.PossessionType), reward.PossessionId, reward.Count, nowMillis)
	}
}

func (h *QuestHandler) applyQuestRewards(user *store.UserState, questId int32, nowMillis int64) {
	h.applyExpAndGoldRewards(user, questId, nowMillis)
	h.applyFirstClearItemRewards(user, questId, nowMillis)
}

func (h *QuestHandler) applyRewardPossession(user *store.UserState, possType model.PossessionType, possId, count int32, nowMillis int64) {
	h.Granter.GrantFull(user, possType, possId, count, nowMillis)
}

func (h *QuestHandler) grantWeaponStoryUnlock(user *store.UserState, weaponId, storyIndex int32, nowMillis int64) bool {
	return store.GrantWeaponStoryUnlock(user, weaponId, storyIndex, nowMillis)
}

var tutorialCompanionChoices = map[int32]int32{
	1: 2,  // bear + fire (Cat=1, Attr=2)
	2: 1,  // bear + wind (Cat=1, Attr=6)
	3: 7,  // doll + fire (Cat=3, Attr=2)
	4: 10, // doll + wind (Cat=3, Attr=6)
}

func (h *QuestHandler) ApplyTutorialReward(user *store.UserState, tutorialType model.TutorialType, choiceId int32, nowMillis int64) []RewardGrant {
	switch tutorialType {
	case model.TutorialTypeCompanion:
		return h.applyCompanionTutorialReward(user, choiceId, nowMillis)
	default:
		return nil
	}
}

func (h *QuestHandler) applyCompanionTutorialReward(user *store.UserState, choiceId int32, nowMillis int64) []RewardGrant {
	companionId, ok := tutorialCompanionChoices[choiceId]
	if !ok {
		log.Printf("[QuestHandler] unknown companion tutorial choiceId=%d", choiceId)
		return nil
	}
	h.Granter.GrantCompanion(user, companionId, nowMillis)
	return []RewardGrant{{
		PossessionType: model.PossessionTypeCompanion,
		PossessionId:   companionId,
		Count:          1,
	}}
}

func (h *QuestHandler) BattleDropRewards(questId int32) []masterdata.BattleDropInfo {
	return h.BattleDropsByQuestId[questId]
}

func (h *QuestHandler) grantWeaponStoryUnlocksForQuestScene(user *store.UserState, questId int32, resultType model.QuestResultType, nowMillis int64) []int32 {
	var changedIds []int32
	if resultType == model.QuestResultTypeHalfResult {
		questDef, ok := h.QuestById[questId]
		if !ok {
			return nil
		}
		rewardGroupId := h.firstClearRewardGroupId(user, questDef)
		for _, reward := range h.FirstClearRewardsByGroupId[rewardGroupId] {
			if model.PossessionType(reward.PossessionType) != model.PossessionTypeWeapon {
				continue
			}
			weaponId := reward.PossessionId
			weapon, ok := h.WeaponById[weaponId]
			if !ok || weapon.WeaponStoryReleaseConditionGroupId == 0 {
				continue
			}
			groupId := weapon.WeaponStoryReleaseConditionGroupId
			for _, cond := range h.ReleaseConditionsByGroupId[groupId] {
				if model.WeaponStoryReleaseConditionType(cond.WeaponStoryReleaseConditionType) == model.WeaponStoryReleaseConditionTypeAcquisition && cond.ConditionValue == 0 {
					if h.grantWeaponStoryUnlock(user, weaponId, cond.StoryIndex, nowMillis) {
						changedIds = append(changedIds, weaponId)
					}
				}
			}
		}
		return changedIds
	}
	if resultType == model.QuestResultTypeFullResult {
		for groupId, conditions := range h.ReleaseConditionsByGroupId {
			for _, cond := range conditions {
				if model.WeaponStoryReleaseConditionType(cond.WeaponStoryReleaseConditionType) == model.WeaponStoryReleaseConditionTypeQuestClear && cond.ConditionValue == questId {
					for _, weaponId := range h.WeaponIdsByReleaseConditionGroupId[groupId] {
						if h.grantWeaponStoryUnlock(user, weaponId, cond.StoryIndex, nowMillis) {
							changedIds = append(changedIds, weaponId)
						}
					}
				}
			}
		}
	}
	return changedIds
}
