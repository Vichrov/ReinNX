package service

import (
	"fmt"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
)

func addCageValues(user *store.UserState, cage *pb.CageMeasurableValues, nowMillis int64) {
	if meters := cage.GetRunningDistanceMeters(); meters > 0 {
		store.AddPlayHistory(user, model.PlayHistoryTypeDistanceWalked, int64(meters), nowMillis)
	}
	if taps := cage.GetMamaTappedCount(); taps > 0 {
		store.AddPlayHistory(user, model.PlayHistoryTypeMamaTaps, int64(taps), nowMillis)
	}
}

func recordCageValues(users store.UserRepository, userId int64, cage *pb.CageMeasurableValues) error {
	if cage.GetRunningDistanceMeters() <= 0 && cage.GetMamaTappedCount() <= 0 {
		return nil
	}

	if _, err := users.UpdateUser(userId, func(user *store.UserState) {
		addCageValues(user, cage, gametime.NowMillis())
	}); err != nil {
		return fmt.Errorf("record cage values: %w", err)
	}

	return nil
}

func addPictureBookValues(user *store.UserState, book *pb.PictureBookMeasurableValues, nowMillis int64) {
	if defeated := book.GetDefeatWizardCount(); defeated > 0 {
		store.AddPlayHistory(user, model.PlayHistoryTypeWizardsDefeated, int64(defeated), nowMillis)
	}

	rhythm := book.GetRhythmInteractionMeasurableValues()
	if questId, started := lastStartedQuestId(user); started && rhythm.GetTapCount() > 0 && rhythm.GetLiveTypeId() > 0 {
		user.LatestRhythmReport = store.RhythmReport{QuestId: questId, TapCount: rhythm.GetTapCount(), ReportDatetime: nowMillis}
	}
}

func lastStartedQuestId(user *store.UserState) (int32, bool) {
	var latest int64
	var questId int32
	for id, quest := range user.Quests {
		if quest.LatestStartDatetime > latest {
			latest, questId = quest.LatestStartDatetime, id
		}
	}

	return questId, latest > 0
}

func recordPictureBookValues(users store.UserRepository, userId int64, book *pb.PictureBookMeasurableValues) error {
	if book.GetDefeatWizardCount() <= 0 && book.GetRhythmInteractionMeasurableValues().GetTapCount() <= 0 {
		return nil
	}

	if _, err := users.UpdateUser(userId, func(user *store.UserState) {
		addPictureBookValues(user, book, gametime.NowMillis())
	}); err != nil {
		return fmt.Errorf("record picture book values: %w", err)
	}

	return nil
}
