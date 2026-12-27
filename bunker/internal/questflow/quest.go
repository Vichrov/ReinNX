package questflow

import (
	"errors"
	"fmt"
	"log"
	"slices"

	"lunar-tear/server/internal/campaign"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/mods"
	"lunar-tear/server/internal/store"
)

// recordClears counts count clears of a quest at nowMillis (upstream), with
// Bunker's daily count: the game shows a daily-limited quest's remaining
// clears as its limit less DailyClearCount when LastClearDatetime is today
// (GMT-8), and Unlimited daily plays leaves DailyClearCount alone.
func recordClears(state store.UserQuestState, count int32, nowMillis int64) store.UserQuestState {
	state.ClearCount += count
	addDailyClears(&state, count, nowMillis)

	return state
}

// addDailyClears counts n clears of a quest today, starting over on a new
// game day (or after Start a new day, gametime.StartOfDay).
func addDailyClears(q *store.UserQuestState, n int32, nowMillis int64) {
	if q.LastClearDatetime < gametime.StartOfDay(nowMillis) {
		q.DailyClearCount = 0
	}
	q.DailyClearCount += modDailyClears(n)
	q.LastClearDatetime = nowMillis
}

func (h *QuestHandler) initQuestState(user *store.UserState, questId int32) {
	quest := user.Quests[questId]
	quest.QuestId = questId
	user.Quests[questId] = quest

	for _, missionId := range slices.Concat(h.MissionIdsByQuestId[questId], h.InvisibleMissionIdsByQuestId[questId]) {
		key := store.QuestMissionKey{QuestId: questId, QuestMissionId: missionId}
		mission := user.QuestMissions[key]
		mission.QuestId = questId
		mission.QuestMissionId = missionId
		user.QuestMissions[key] = mission
	}
}

func isMainQuestPlayable(quest masterdata.EntityMQuest) bool {
	if quest.IsRunInTheBackground {
		// A background quest is still actively played — and must NOT be
		// auto-cleared on start — when it carries battle content (a non-zero
		// recommended deck power, e.g. quests 500/515/30515). Pure cutscene
		// background quests have RecommendedDeckPower == 0.
		return quest.RecommendedDeckPower > 0
	}
	return quest.IsCountedAsQuest
}

func (h *QuestHandler) clearQuestMissions(user *store.UserState, questId int32, nowMillis int64) {
	for _, missionId := range h.MissionIdsByQuestId[questId] {
		key := store.QuestMissionKey{QuestId: questId, QuestMissionId: missionId}
		mission := user.QuestMissions[key]
		mission.IsClear = true
		mission.ProgressValue = 1
		mission.LatestClearDatetime = nowMillis
		user.QuestMissions[key] = mission
	}
}

func (h *QuestHandler) HandleQuestStart(user *store.UserState, questId int32, isBattleOnly, isMainFlow bool, userDeckNumber int32, nowMillis int64) {
	h.handleQuestStartInternal(user, questId, isBattleOnly, isMainFlow, userDeckNumber, false, nowMillis)
}

func (h *QuestHandler) HandleQuestStartReplay(user *store.UserState, questId int32, isBattleOnly bool, userDeckNumber int32, nowMillis int64) {
	h.handleQuestStartInternal(user, questId, isBattleOnly, false, userDeckNumber, true, nowMillis)
}

func (h *QuestHandler) handleQuestStartInternal(user *store.UserState, questId int32, isBattleOnly, isMainFlow bool, userDeckNumber int32, isReplayFlow bool, nowMillis int64) {
	quest, ok := h.QuestById[questId]
	if !ok {
		panic(fmt.Sprintf("unknown questId=%d for HandleQuestStart", questId))
	}

	user.Ext.Quest.ReplayResult = nil
	h.initQuestState(user, questId)
	store.ResetQuestBattle(user, questId) // upstream's quest mission facts
	ResetBattleStats(user)                // Bunker's run record (replay receipts, the battle deck)
	if quest.Stamina > 0 {
		stamina := h.staminaWithCampaign(user, quest.Stamina, h.targetForMain(questId), nowMillis)
		store.ConsumeStamina(user, stamina, h.MaxStaminaByLevel[user.Status.Level]*1000, nowMillis)
	}

	questState := user.Quests[questId]
	questState.IsBattleOnly = isBattleOnly
	questState.UserDeckNumber = userDeckNumber

	isCleared := questState.QuestStateType == model.UserQuestStateTypeCleared
	isMenuPick := !isReplayFlow && !isMainFlow

	switch {
	case isMenuPick:
		snapshotMainQuestIfNeeded(user)
		user.MainQuest.CurrentQuestFlowType = int32(model.QuestFlowTypeSubFlow)
		sceneId := h.menuPickSceneId(questId, isBattleOnly)
		user.MainQuest.ProgressQuestSceneId = sceneId
		user.MainQuest.ProgressHeadQuestSceneId = sceneId
		user.MainQuest.ProgressQuestFlowType = int32(model.QuestFlowTypeMainFlow)
		user.PortalCageStatus.IsCurrentProgress = false
		user.PortalCageStatus.LatestVersion = nowMillis
		user.SideStoryActiveProgress = store.SideStoryActiveProgress{LatestVersion: nowMillis}
		user.MainQuest.LatestVersion = nowMillis
		log.Printf("[HandleQuestStart] QuestMenuPick quest=%d isBattleOnly=%v scene=%d cleared=%v",
			questId, isBattleOnly, sceneId, isCleared)
		if isCleared {
			questState.LatestStartDatetime = nowMillis
			user.Quests[questId] = questState
			return
		}

	case isReplayFlow:
		h.applyReplayStart(user, quest, questState, nowMillis)
		return
	}

	if isCleared {
		questState.QuestStateType = model.UserQuestStateTypeActive
		questState.LatestStartDatetime = nowMillis
		user.Quests[questId] = questState
		return
	}

	if isMainQuestPlayable(quest) {
		user.MainQuest.CurrentQuestFlowType = int32(model.QuestFlowTypeMainFlow)
		questState.QuestStateType = model.UserQuestStateTypeActive
		questState.LatestStartDatetime = nowMillis
	} else {
		questState.QuestStateType = model.UserQuestStateTypeCleared
		questState.ClearCount = 1
		addDailyClears(&questState, 1, nowMillis)
		h.registerBeginnerCampaign(user, questId, nowMillis)
		if sceneIds := h.SceneIdsByQuestId[questId]; len(sceneIds) > 0 {
			firstSceneId := sceneIds[0]
			prevSceneId := user.MainQuest.CurrentQuestSceneId
			h.advanceMainFlowScene(user, questId, firstSceneId)
			user.MainQuest.CurrentQuestFlowType = int32(model.QuestFlowTypeMainFlow)
			log.Printf("[HandleQuestStart] background quest %d auto-cleared, scene %d -> %d", questId, prevSceneId, firstSceneId)
		}
	}
	user.Quests[questId] = questState
}

func snapshotMainQuestIfNeeded(user *store.UserState) {
	if user.MainQuest.SavedContext.Active {
		return
	}
	user.MainQuest.SavedContext = store.SavedQuestContext{
		Active:                  true,
		CurrentQuestSceneId:     user.MainQuest.CurrentQuestSceneId,
		HeadQuestSceneId:        user.MainQuest.HeadQuestSceneId,
		CurrentMainQuestRouteId: user.MainQuest.CurrentMainQuestRouteId,
		MainQuestSeasonId:       user.MainQuest.MainQuestSeasonId,
		IsReachedLastQuestScene: user.MainQuest.IsReachedLastQuestScene,
		PortalCageInProgress:    user.PortalCageStatus.IsCurrentProgress,
		CurrentQuestFlowType:    user.MainQuest.CurrentQuestFlowType,
	}
}

func (h *QuestHandler) applyReplayStart(user *store.UserState, quest masterdata.EntityMQuest, questState store.UserQuestState, nowMillis int64) {
	questId := questState.QuestId
	flowType := h.replayFlowTypeFromQuestId(user, questId)
	if model.IsReplayQuestFlowType(user.MainQuest.CurrentQuestFlowType) {
		flowType = model.QuestFlowType(user.MainQuest.CurrentQuestFlowType)
	}
	user.MainQuest.CurrentQuestFlowType = int32(flowType)
	user.MainQuest.LatestVersion = nowMillis

	questState.LatestStartDatetime = nowMillis

	if isMainQuestPlayable(quest) {
		questState.QuestStateType = model.UserQuestStateTypeActive
		user.Quests[questId] = questState
	} else {
		if questState.QuestStateType != model.UserQuestStateTypeCleared {
			questState.QuestStateType = model.UserQuestStateTypeCleared
			questState = recordClears(questState, 1, nowMillis)
		}
		user.Quests[questId] = questState
		if sceneIds := h.SceneIdsByQuestId[questId]; len(sceneIds) > 0 {
			h.advanceReplayFlowScene(user, sceneIds[0])
		}
	}

	log.Printf("[HandleQuestStart] replay quest=%d flowType=%s isBattleOnly=%v playable=%v current=%d head=%d",
		questId, flowType, questState.IsBattleOnly, isMainQuestPlayable(quest),
		user.MainQuest.ReplayFlowCurrentQuestSceneId,
		user.MainQuest.ReplayFlowHeadQuestSceneId)
}

func (h *QuestHandler) menuPickSceneId(questId int32, isBattleOnly bool) int32 {
	if isBattleOnly {
		if v, ok := h.BattleOnlyTargetSceneIdFor(questId); ok {
			return v
		}
	}
	if scenes := h.SceneIdsByQuestId[questId]; len(scenes) > 0 {
		return scenes[0]
	}
	return 0
}

func (h *QuestHandler) applyQuestVictory(user *store.UserState, questId int32, target campaign.QuestTarget, outcome *FinishOutcome, nowMillis int64, wasReplay bool) {
	questState := user.Quests[questId]
	h.applyExpAndGoldRewards(user, questId, target, nowMillis)
	if !questState.IsRewardGranted {
		if !wasReplay {
			h.applyFirstClearItemRewards(user, questId, nowMillis)
			outcome.ChangedWeaponStoryIds = append(outcome.ChangedWeaponStoryIds,
				h.grantWeaponStoryUnlocksForQuestScene(user, questId, model.QuestResultTypeHalfResult, nowMillis)...)
			outcome.ChangedWeaponStoryIds = append(outcome.ChangedWeaponStoryIds,
				h.grantWeaponStoryUnlocksForQuestScene(user, questId, model.QuestResultTypeFullResult, nowMillis)...)
		}

		questState.IsRewardGranted = true
	}
	// Missions pay when they clear, on the first clear or any later win
	// (recordQuestMissions settles the invisible ones at the finish).
	for _, r := range outcome.MissionClearRewards {
		h.applyRewardPossession(user, r.PossessionType, r.PossessionId, r.Count, nowMillis)
	}
	for _, r := range outcome.MissionClearCompleteRewards {
		h.applyRewardPossession(user, r.PossessionType, r.PossessionId, r.Count, nowMillis)
	}
	h.markMissionsCleared(user, questId, outcome.clearedMissionIds, nowMillis)
	raritySet, subCountSet := parseAutoSaleRules(user.AutoSaleSettings)
	// Bunker: the deck's quest bonus drops (quest_bonus.go), then the drops as
	// granted (memoirs rolled one by one) for the result screen.
	if deck, ok := battleDeck(user, questId); ok {
		outcome.DropRewards = h.addQuestBonusDrops(outcome.DropRewards, user, h.QuestById[questId], deck, nowMillis)
	}
	outcome.DropRewards = h.grantDropRewards(user, outcome.DropRewards, raritySet, subCountSet, nowMillis)
	for _, reward := range outcome.ReplayFlowFirstClearRewards {
		h.applyRewardPossession(user, reward.PossessionType, reward.PossessionId, reward.Count, nowMillis)
	}
	if len(outcome.ReplayFlowFirstClearRewards) > 0 {
		user.QuestReplayFlowRewardGroups[h.QuestById[questId].QuestReplayFlowRewardGroupId] = store.QuestReplayFlowRewardGroup{
			ReceiveDatetime: nowMillis,
			LatestVersion:   nowMillis,
		}
	}
	questState.QuestStateType = model.UserQuestStateTypeCleared
	questState = recordClears(questState, 1, nowMillis)
	questState.IsBattleOnly = false
	user.Quests[questId] = questState
	h.registerBeginnerCampaign(user, questId, nowMillis)
}

func (h *QuestHandler) finalizeChainPreviousQuest(user *store.UserState, questId int32, nowMillis int64) {
	if _, ok := h.QuestById[questId]; !ok {
		return
	}
	h.initQuestState(user, questId)
	questState := user.Quests[questId]
	if questState.QuestStateType == model.UserQuestStateTypeCleared {
		return
	}
	if !questState.IsRewardGranted {
		h.applyQuestRewards(user, questId, h.targetForMain(questId), nowMillis)
		questState.IsRewardGranted = true
	}
	questState.QuestStateType = model.UserQuestStateTypeCleared
	questState = recordClears(questState, 1, nowMillis)
	questState.IsBattleOnly = false
	user.Quests[questId] = questState
	h.registerBeginnerCampaign(user, questId, nowMillis)
	h.clearQuestMissions(user, questId, nowMillis)
	log.Printf("[HandleMainQuestSceneProgress] finalized chain-previous quest %d (cleared)", questId)
}

func questStateAfterDefeat(clearCount int32) model.UserQuestStateType {
	if clearCount > 0 {
		return model.UserQuestStateTypeCleared
	}
	return model.UserQuestStateTypeChallenged
}

func settleQuestStateAfterFinish(user *store.UserState, questId int32, isVictory bool) {
	if isVictory {
		return
	}

	qs := user.Quests[questId]
	qs.QuestStateType = questStateAfterDefeat(qs.ClearCount)
	qs.IsBattleOnly = false // Bunker: a lost battle-only run is not still in progress
	user.Quests[questId] = qs
}

// settleLostQuestState sets a quest's state after a retire or wipe: Cleared
// if it was ever cleared, else Challenged (4). The client's
// CalculatorQuest.IsChallengeQuest counts both as challenged, which the
// QUEST_CHALLENGE release condition reads (quest 385 opens 382-387).
func settleLostQuestState(user *store.UserState, questId int32) {
	settleQuestStateAfterFinish(user, questId, false)
}

func (h *QuestHandler) HandleQuestFinish(user *store.UserState, questId int32, isRetired, isAnnihilated bool, nowMillis int64) FinishOutcome {
	quest, ok := h.QuestById[questId]
	if !ok {
		panic(fmt.Sprintf("unknown questId=%d for HandleQuestFinish", questId))
	}

	h.initQuestState(user, questId)

	wasMenuReplay := user.MainQuest.SavedContext.Active
	wasReplay := !wasMenuReplay && model.IsReplayQuestFlowType(user.MainQuest.CurrentQuestFlowType)

	sceneId := user.MainQuest.ReplayFlowCurrentQuestSceneId
	recordReplay := wasReplay && !isRetired && !isAnnihilated && sceneId != 0 && user.QuestAutoOrbit.MaxAutoOrbitCount == 0
	battle := user.Ext.Quest.Battle
	receipt := user.Ext.Quest.ReplayResult
	if recordReplay && receipt != nil && receipt.QuestId == questId && receipt.SceneId == sceneId &&
		battle.Waves == 0 && battle.DeckNumber == 0 && user.Quests[questId].QuestStateType == model.UserQuestStateTypeCleared {
		// Loading the closing story can repopulate these progress fields.
		user.MainQuest.ProgressQuestSceneId = 0
		user.MainQuest.ProgressHeadQuestSceneId = 0
		return FinishOutcome{DropRewards: receipt.Drops, ReplayFlowFirstClearRewards: receipt.FirstClear}
	}
	user.Ext.Quest.ReplayResult = nil

	isVictory := !isRetired && !isAnnihilated

	var outcome FinishOutcome
	if isVictory {
		// Continue can enter the next battle without a StartMainQuest request.
		// Its waves still identify the player's quest deck.
		if battle.DeckType == int32(model.DeckTypeQuest) && battle.DeckNumber > 0 && !h.RentalQuestIds[questId] {
			key := store.DeckKey{DeckType: model.DeckTypeQuest, UserDeckNumber: battle.DeckNumber}
			if _, ok := user.Decks[key]; ok {
				row := user.Quests[questId]
				row.UserDeckNumber = battle.DeckNumber
				user.Quests[questId] = row
			}
		}
		target := h.targetForMain(questId)
		outcome = h.evaluateFinishOutcome(user, questId, target, wasReplay, nowMillis)
		h.applyQuestVictory(user, questId, target, &outcome, nowMillis, wasReplay)
		if recordReplay && battle.Waves > 0 {
			user.Ext.Quest.ReplayResult = &store.QuestReplayResult{QuestId: questId, SceneId: sceneId,
				Drops: outcome.DropRewards, FirstClear: outcome.ReplayFlowFirstClearRewards}
		}

		// A replay-flow finish must NOT move the MainFlow scene pointer: the
		// finished quest is a replay-variant (30000+) with no chapter, so a
		// replay scene left in CurrentQuestSceneId makes the client world map's
		// CalculatorWorldMap.GetCurrentSeasonId resolve chapter 0 and NRE. The
		// replay's own position is tracked in ReplayFlowCurrentQuestSceneId.
		if isMainQuestPlayable(quest) && !wasMenuReplay && !wasReplay {
			finishSceneId := h.getLastMainFlowSceneId(questId)
			// Both result types can award victory before the final field.
			// Subsequent fields advance the checkpoint as the player enters them.
			if scene, ok := h.SceneById[user.MainQuest.ProgressQuestSceneId]; ok && scene.QuestId == questId {
				switch model.QuestResultType(scene.QuestResultType) {
				case model.QuestResultTypeHalfResult:
					finishSceneId = scene.QuestSceneId
				case model.QuestResultTypeFullResult:
					// After the full result of a chapter's last quest the game leaves
					// the quest without entering the scene behind it (quest 61: 211,
					// then 261), so that finish goes to the end of the quest.
					if last, ok := h.ChapterLastSceneByQuestId[questId]; !ok || h.SceneById[last].QuestId != questId {
						finishSceneId = scene.QuestSceneId
					}
				}
			}
			h.advanceMainFlowScene(user, questId, finishSceneId)
		}
	}

	consumed := h.staminaWithCampaign(user, quest.Stamina, h.targetForMain(questId), nowMillis)
	if isRetired && !isAnnihilated && consumed > 1 {
		refund := consumed - 1
		maxMillis := h.MaxStaminaByLevel[user.Status.Level] * 1000
		store.RecoverStamina(user, refund*1000, maxMillis, nowMillis)
	}

	settleQuestStateAfterFinish(user, questId, isVictory)

	user.MainQuest.ProgressQuestSceneId = 0
	user.MainQuest.ProgressHeadQuestSceneId = 0
	if !wasReplay {
		// Keep replay flow types on replay finish so the client's
		// Story.ApplyNewestPlayingScene keeps _isReplayed=true (popup result UI).
		user.MainQuest.ProgressQuestFlowType = 0
		user.MainQuest.CurrentQuestFlowType = int32(model.QuestFlowTypeUnknown)
	}

	if wasMenuReplay {
		ctx := user.MainQuest.SavedContext
		user.MainQuest.CurrentQuestSceneId = ctx.CurrentQuestSceneId
		user.MainQuest.HeadQuestSceneId = ctx.HeadQuestSceneId
		user.MainQuest.CurrentMainQuestRouteId = ctx.CurrentMainQuestRouteId
		user.MainQuest.MainQuestSeasonId = ctx.MainQuestSeasonId
		user.MainQuest.IsReachedLastQuestScene = ctx.IsReachedLastQuestScene
		user.MainQuest.CurrentQuestFlowType = ctx.CurrentQuestFlowType
		user.PortalCageStatus.IsCurrentProgress = ctx.PortalCageInProgress
		user.PortalCageStatus.LatestVersion = nowMillis
		user.MainQuest.SavedContext = store.SavedQuestContext{}
		user.MainQuest.LatestVersion = nowMillis
		log.Printf("[HandleQuestFinish] restored snapshot for quest %d (route=%d season=%d scene=%d head=%d cage=%v flow=%d)",
			questId, ctx.CurrentMainQuestRouteId, ctx.MainQuestSeasonId,
			ctx.CurrentQuestSceneId, ctx.HeadQuestSceneId, ctx.PortalCageInProgress, ctx.CurrentQuestFlowType)
	}

	if !wasReplay {
		h.recordQuestMissions(user, questId, isVictory, nowMillis)
	}
	ResetBattleStats(user)
	return outcome
}

// Bunker: upstream's CheckQuestSkip (NetworkMessageCode refusals) is
// dropped; Bunker's skip (ErrSkipRefused, skipAllowed, checkSkip with the
// free-stamina and skip-ticket mods) is what service/quest_main.go calls.

// ErrSkipRefused is returned (wrapped) when a skip is not allowed; nothing
// has been changed.
var ErrSkipRefused = errors.New("quest skip refused")

// HandleQuestSkip clears a quest skipCount times with skip tickets. It
// refuses, changing nothing, when the count is outside 1..QUEST_SKIP_MAX_COUNT_AT_ONCE
// or the tickets or stamina are short. deckNumber is the quest deck that gets
// the character and costume EXP and whose quest bonuses apply; questChapterId
// is the chapter the game skips it in (0 when it names none).
func (h *QuestHandler) HandleQuestSkip(user *store.UserState, questId, questChapterId, skipCount, deckNumber int32, nowMillis int64) (FinishOutcome, error) {
	questDef, ok := h.QuestById[questId]
	if !ok {
		return FinishOutcome{}, fmt.Errorf("%w: unknown questId=%d", ErrSkipRefused, questId)
	}

	target := h.skipTarget(questId, questChapterId, nowMillis) // Bunker: the quest's own kind (bunker_skip_target.go)
	maxMillis := h.MaxStaminaByLevel[user.Status.Level] * 1000
	perSkipStamina := h.staminaWithCampaign(user, questDef.Stamina, target, nowMillis)
	skipTicketId := h.Config.ConsumableItemIdForQuestSkipTicket
	if err := skipAllowed(questDef.IsUsableSkipTicket, questDef.DailyClearableCount, user.Quests[questId], skipCount, nowMillis); err != nil {
		return FinishOutcome{}, fmt.Errorf("quest %d: %w", questId, err)
	}
	if err := h.checkSkip(user, skipCount, perSkipStamina, skipTicketId, maxMillis, nowMillis); err != nil {
		return FinishOutcome{}, fmt.Errorf("quest %d: %w", questId, err)
	}

	store.ConsumeStamina(user, perSkipStamina*skipCount, maxMillis, nowMillis)
	user.ConsumableItems[skipTicketId] -= modSkipTickets(skipCount)

	raritySet, subCountSet := parseAutoSaleRules(user.AutoSaleSettings)
	deck, hasDeck := user.Decks[store.DeckKey{DeckType: model.DeckTypeQuest, UserDeckNumber: deckNumber}]
	var allDrops []RewardGrant
	for range skipCount {
		drops := h.computeDropRewards(user, questDef, target, nowMillis)
		if hasDeck {
			drops = h.addQuestBonusDrops(drops, user, questDef, deck, nowMillis)
		}
		drops = h.grantDropRewards(user, drops, raritySet, subCountSet, nowMillis)
		allDrops = append(allDrops, drops...)

		if questDef.Gold != 0 {
			// Upstream's clear-gold campaigns, then Bunker's mods and costume
			// collection bonus (bunker_collection_bonus.go).
			user.ConsumableItems[h.Config.ConsumableItemIdForGold] += withPermil(modScaleGold(h.clearGoldWithCampaign(user, questDef.Gold, target, nowMillis)), h.mainChapterCollectionPermil(user, questId, masterdata.CollectionBonusGold, nowMillis))
		}
		h.applyExpRewards(user, questId, deckNumber, nowMillis) // the skip's deck, as its bonus drops (Lunar Tear 957739f)
	}

	questState := user.Quests[questId]
	questState.UserDeckNumber = deckNumber
	questState = recordClears(questState, skipCount, nowMillis)
	user.Quests[questId] = questState
	store.AddPlayHistory(user, model.PlayHistoryTypeQuestSkipClears, int64(skipCount), nowMillis)

	log.Printf("[HandleQuestSkip] questId=%d skipCount=%d drops=%d gold=%d", questId, skipCount, len(allDrops), questDef.Gold*skipCount)
	return FinishOutcome{DropRewards: allDrops}, nil
}

// skipAllowed refuses a skip of a quest that takes no skip tickets, one not
// yet cleared, or more skips than its daily clears have left (Lunar Tear
// 3bea489). With Unlimited daily plays on, clears are not counted, so the
// daily limit never stops a skip.
func skipAllowed(usesTickets bool, dailyLimit int32, q store.UserQuestState, skipCount int32, nowMillis int64) error {
	if !usesTickets {
		return fmt.Errorf("%w: quest takes no skip tickets", ErrSkipRefused)
	}
	if q.ClearCount < 1 && q.QuestStateType != model.UserQuestStateTypeCleared {
		return fmt.Errorf("%w: quest not cleared yet", ErrSkipRefused)
	}
	if dailyLimit != 0 {
		clearedToday := q.DailyClearCount
		if q.LastClearDatetime < gametime.StartOfDay(nowMillis) {
			clearedToday = 0
		}
		if clearedToday+modDailyClears(skipCount) > dailyLimit {
			return fmt.Errorf("%w: %d of %d daily clears used", ErrSkipRefused, clearedToday, dailyLimit)
		}
	}
	return nil
}

// checkSkip refuses a skip the player cannot pay for (settled stamina is
// compared, as ConsumeStamina settles before it spends).
func (h *QuestHandler) checkSkip(user *store.UserState, skipCount, perSkipStamina, skipTicketId, maxMillis int32, nowMillis int64) error {
	limit := int32(100)
	if h.Config != nil && h.Config.QuestSkipMaxCountAtOnce > 0 {
		limit = h.Config.QuestSkipMaxCountAtOnce
	}
	if skipCount <= 0 || skipCount > limit {
		return fmt.Errorf("%w: skipCount %d outside 1..%d", ErrSkipRefused, skipCount, limit)
	}
	if have := user.ConsumableItems[skipTicketId]; have < modSkipTickets(skipCount) {
		return fmt.Errorf("%w: %d skip tickets, %d needed", ErrSkipRefused, have, skipCount)
	}
	probe := *user
	store.SettleStamina(&probe, maxMillis, nowMillis)
	if need := int64(perSkipStamina) * int64(skipCount) * 1000; !mods.Get().StaminaFree && int64(probe.Status.StaminaMilliValue) < need {
		return fmt.Errorf("%w: stamina %d/1000, %d needed", ErrSkipRefused, probe.Status.StaminaMilliValue, need/1000)
	}
	return nil
}

func (h *QuestHandler) HandleQuestRestart(user *store.UserState, questId int32, nowMillis int64) {
	questDef, ok := h.QuestById[questId]
	// Only seed CurrentQuestFlowType when it's not already set (initial
	// natural progression). Don't clobber an in-flight ReplayFlow (Map Play
	// resume).
	if ok && isMainQuestPlayable(questDef) && user.MainQuest.CurrentQuestFlowType == 0 {
		user.MainQuest.CurrentQuestFlowType = int32(model.QuestFlowTypeMainFlow)
	}

	h.initQuestState(user, questId)
	store.ResetQuestBattle(user, questId)

	quest := user.Quests[questId]
	quest.QuestStateType = model.UserQuestStateTypeActive
	quest.LatestStartDatetime = nowMillis
	user.Quests[questId] = quest
}
