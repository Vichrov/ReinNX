package service

import (
	"context"
	"fmt"
	"log"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
)

func (s *QuestServiceServer) ReceiveTowerAccumulationReward(ctx context.Context, req *pb.ReceiveTowerAccumulationRewardRequest) (*pb.ReceiveTowerAccumulationRewardResponse, error) {
	log.Printf("[QuestService] ReceiveTowerAccumulationReward: eventQuestChapterId=%d targetMissionClearCount=%d",
		req.EventQuestChapterId, req.TargetMissionClearCount)

	cat := s.holder.Get()
	tower := cat.Tower
	granter := cat.QuestHandler.Granter

	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()

	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		key := towerBase(req.EventQuestChapterId)
		rec := user.TowerAccumulationRewards[key]
		old := rec.LatestRewardReceiveQuestMissionClearCount

		// No more than the tower's missions the player has cleared (Lunar Tear 3bea489).
		target := min(req.TargetMissionClearCount, clearedMissionCount(user, tower.QuestIdsByChapter[req.EventQuestChapterId]))
		items, highest := tower.CollectRewards(req.EventQuestChapterId, old, target)
		if highest <= old {
			log.Printf("[QuestService] ReceiveTowerAccumulationReward: nothing to grant for chapter=%d (claimed=%d, target=%d)",
				req.EventQuestChapterId, old, target)
			return
		}

		for _, it := range items {
			granter.GrantFull(user, model.PossessionType(it.PossessionType), it.PossessionId, it.Count, nowMillis)
		}

		rec.EventQuestChapterId = key
		rec.LatestRewardReceiveQuestMissionClearCount = highest
		rec.LatestVersion = nowMillis
		user.TowerAccumulationRewards[key] = rec

		log.Printf("[QuestService] ReceiveTowerAccumulationReward: chapter=%d granted %d item(s), claimed %d -> %d",
			req.EventQuestChapterId, len(items), old, highest)
	})
	if err != nil {
		return nil, fmt.Errorf("quest receive tower accumulation reward: %w", err)
	}

	return &pb.ReceiveTowerAccumulationRewardResponse{}, nil
}
