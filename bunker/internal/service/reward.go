package service

import (
	"context"
	"fmt"
	"log"
	"maps"
	"slices"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"

	emptypb "google.golang.org/protobuf/types/known/emptypb"
)

type RewardServiceServer struct {
	pb.UnimplementedRewardServiceServer
	users    store.UserRepository
	sessions store.SessionRepository
	holder   *runtime.Holder
}

func NewRewardServiceServer(users store.UserRepository, sessions store.SessionRepository, holder *runtime.Holder) *RewardServiceServer {
	return &RewardServiceServer{users: users, sessions: sessions, holder: holder}
}
func (s *RewardServiceServer) ReceiveBigHuntReward(ctx context.Context, _ *emptypb.Empty) (*pb.ReceiveBigHuntRewardResponse, error) {
	log.Printf("[RewardService] ReceiveBigHuntReward")

	cat := s.holder.Get()
	bhCatalog := cat.BigHunt
	granter := cat.QuestHandler.Granter
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()
	weeklyVersion := gametime.WeeklyVersion(nowMillis)
	lastWeekVersion := gametime.PreviousWeeklyVersion(weeklyVersion)

	var weeklyScoreResults []*pb.WeeklyScoreResult
	var lastWeekRewards []*pb.BigHuntReward
	isReceived := false

	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		if !masterdata.BigHuntWeeklyClaimable(user.BigHuntWeeklyStatuses, lastWeekVersion) {
			return
		}

		var paid []masterdata.RewardItem
		for _, bossId := range slices.Sorted(maps.Keys(bhCatalog.BossByBossId)) {
			boss := bhCatalog.BossByBossId[bossId]
			lastWeek, ok := user.BigHuntWeeklyMaxScores[store.BigHuntWeeklyScoreKey{
				BigHuntWeeklyVersion: lastWeekVersion,
				AttributeType:        boss.AttributeType,
			}]
			if !ok {
				continue
			}

			paid = append(paid, bhCatalog.WeeklyAttributeRewards(boss.AttributeType, lastWeekVersion, lastWeek.MaxScore)...)

			beforeScore := user.BigHuntWeeklyMaxScores[store.BigHuntWeeklyScoreKey{
				BigHuntWeeklyVersion: gametime.PreviousWeeklyVersion(lastWeekVersion),
				AttributeType:        boss.AttributeType,
			}].MaxScore
			currentScore := user.BigHuntWeeklyMaxScores[store.BigHuntWeeklyScoreKey{
				BigHuntWeeklyVersion: weeklyVersion,
				AttributeType:        boss.AttributeType,
			}].MaxScore
			weeklyScoreResults = append(weeklyScoreResults, &pb.WeeklyScoreResult{
				AttributeType:           boss.AttributeType,
				BeforeMaxScore:          beforeScore,
				CurrentMaxScore:         currentScore,
				AfterMaxScore:           lastWeek.MaxScore,
				BeforeAssetGradeIconId:  bhCatalog.ResolveGradeIconId(bossId, beforeScore),
				CurrentAssetGradeIconId: bhCatalog.ResolveGradeIconId(bossId, currentScore),
				AfterAssetGradeIconId:   bhCatalog.ResolveGradeIconId(bossId, lastWeek.MaxScore),
			})
		}

		for _, item := range masterdata.SumRewardItems(paid) {
			granter.GrantFull(user, model.PossessionType(item.PossessionType), item.PossessionId, item.Count, nowMillis)
			lastWeekRewards = append(lastWeekRewards, &pb.BigHuntReward{
				PossessionType: item.PossessionType,
				PossessionId:   item.PossessionId,
				Count:          item.Count,
			})
		}

		user.BigHuntWeeklyStatuses[lastWeekVersion] = store.BigHuntWeeklyStatus{
			IsReceivedWeeklyReward: true,
			LatestVersion:          nowMillis,
		}
		isReceived = true
	})
	if err != nil {
		return nil, fmt.Errorf("reward receive big hunt reward: %w", err)
	}

	if lastWeekRewards == nil {
		lastWeekRewards = []*pb.BigHuntReward{}
	}
	if weeklyScoreResults == nil {
		weeklyScoreResults = []*pb.WeeklyScoreResult{}
	}

	return &pb.ReceiveBigHuntRewardResponse{
		WeeklyScoreResult:           weeklyScoreResults,
		WeeklyScoreReward:           []*pb.BigHuntReward{},
		IsReceivedWeeklyScoreReward: isReceived,
		LastWeekWeeklyScoreReward:   lastWeekRewards,
	}, nil
}
