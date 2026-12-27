// Run a copy of this generator INSIDE a 0.6.4-rc1 checkout to exercise the
// actual old gob type descriptors. It creates a new, synthetic profile only.
package main

import (
	"encoding/gob"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
	"os"
)

func main() {
	u := store.SeedUserState(1, "nx-local", 1700000000000, model.DefaultPlatform)
	u.EnsureMaps()
	u.Profile.Name = "Тест"
	u.Ext.SceneChoices = map[int32]store.SceneChoiceState{55: {QuestSceneChoiceGroupingId: 55, QuestSceneChoiceEffectId: 101, LatestVersion: 1700000000123}}
	u.Ext.SceneChoiceHistory = map[int32]int64{101: 1700000000123}
	u.Ext.LevelBonusConfirmed = map[int32]int32{445: 40}
	u.Ext.LevelBonusKept = map[int32]int32{445: 3}
	u.Ext.BoxMonth = map[int32]int64{123: 1700000000000}
	u.Ext.Beginner = store.CampaignJoinState{CampaignId: 37, Datetime: 1700000000000}
	u.Ext.Comeback = store.CampaignJoinState{CampaignId: 79, Datetime: 1700000000000}
	u.Ext.DailyGroupReward = store.DailyGroupRewardState{LastRewardReceiveEventQuestDailyGroupId: 101, LastRewardReceiveDatetime: 1700000000123}
	u.Ext.Pvp.OpponentDecks = map[int64]int32{15: 1234}
	u.Ext.Pvp.SeasonResult = &store.PvpWeeklyResult{FinalPoint: 300}
	u.NXPurchasePending = "local-test"
	u.ConsumableItems[1205] = 2
	u.ConsumableItems[1210] = 1
	u.Materials[23] = 12
	u.MainQuest.CurrentMainQuestRouteId = 3
	u.Quests[2] = store.UserQuestState{QuestId: 2, ClearCount: 7}
	u.Decks[store.DeckKey{DeckType: 1, UserDeckNumber: 1}] = store.DeckState{DeckType: 1, UserDeckNumber: 1, UserDeckCharacterUuid02: "oldSlot"}
	u.Weapons["test"] = store.WeaponState{UserWeaponUuid: "test", WeaponId: 901, Level: 29, IsProtected: true}
	if err := gob.NewEncoder(os.Stdout).Encode(u); err != nil {
		panic(err)
	}
}
