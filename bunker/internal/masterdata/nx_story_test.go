package masterdata

import (
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
	"testing"
)

func TestNXHiddenStoryClaim(t *testing.T) {
	cond := &gimmickCondition{funcType: int32(model.EvaluateConditionFunctionTypeQuestMissionClear), evalType: evalTypeIdContain, values: []int64{10, 500087}}
	cat := GimmickCatalog{stories: map[int32]hiddenStory{3: {schedule: gimmickScheduleEntry{ScheduleId: 99, StartDatetime: 1, EndDatetime: 10}, marker: GimmickOrnamentRef{GimmickId: 42, OrnamentIndex: 1}, clear: cond}}, gimmickTypes: map[int32]model.GimmickType{42: model.GimmickTypeReport}}
	u := new(store.UserState)
	u.EnsureMaps()
	if cat.CanClaimStory(u, 99, 3, 42, 1, 7) {
		t.Fatal("unearned report")
	}
	u.QuestMissions[store.QuestMissionKey{QuestId: 10, QuestMissionId: 500087}] = store.UserQuestMissionState{IsClear: true}
	if !cat.CanClaimStory(u, 99, 3, 42, 1, 7) {
		t.Fatal("earlier report incorrectly required")
	}
	if cat.CanClaimStory(u, 99, 3, 43, 1, 7) || cat.CanClaimStory(u, 98, 3, 42, 1, 7) || cat.CanClaimStory(u, 99, 3, 42, 1, 10) || cat.CanClaimStory(u, 99, 4, 42, 1, 7) {
		t.Fatal("wrong schedule, marker, time or sequence")
	}
}
