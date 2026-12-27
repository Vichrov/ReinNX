package service

import (
	"context"
	"fmt"
	"log"
	"slices"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/missions"
	"lunar-tear/server/internal/model"

	"lunar-tear/server/internal/questflow"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"
	"lunar-tear/server/internal/userdata"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	emptypb "google.golang.org/protobuf/types/known/emptypb"
)

type QuestServiceServer struct {
	pb.UnimplementedQuestServiceServer
	users    store.UserRepository
	sessions store.SessionRepository
	holder   *runtime.Holder
}

func NewQuestServiceServer(users store.UserRepository, sessions store.SessionRepository, holder *runtime.Holder) *QuestServiceServer {
	if holder == nil {
		panic("runtime holder is required")
	}
	return &QuestServiceServer{users: users, sessions: sessions, holder: holder}
}

func (s *QuestServiceServer) UpdateMainFlowSceneProgress(ctx context.Context, req *pb.UpdateMainFlowSceneProgressRequest) (*pb.UpdateMainFlowSceneProgressResponse, error) {
	log.Printf("[QuestService] UpdateMainFlowSceneProgress: questSceneId=%d", req.QuestSceneId)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		engine.HandleMainFlowSceneProgress(user, req.QuestSceneId, gametime.NowMillis())
	})
	if err != nil {
		return nil, fmt.Errorf("quest update main flow scene progress: %w", err)
	}

	return &pb.UpdateMainFlowSceneProgressResponse{}, nil
}

func (s *QuestServiceServer) UpdateReplayFlowSceneProgress(ctx context.Context, req *pb.UpdateReplayFlowSceneProgressRequest) (*pb.UpdateReplayFlowSceneProgressResponse, error) {
	log.Printf("[QuestService] UpdateReplayFlowSceneProgress: questSceneId=%d", req.QuestSceneId)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		engine.HandleReplayFlowSceneProgress(user, req.QuestSceneId, gametime.NowMillis())
	})
	if err != nil {
		return nil, fmt.Errorf("quest update replay flow scene progress: %w", err)
	}

	return &pb.UpdateReplayFlowSceneProgressResponse{}, nil
}

func (s *QuestServiceServer) UpdateMainQuestSceneProgress(ctx context.Context, req *pb.UpdateMainQuestSceneProgressRequest) (*pb.UpdateMainQuestSceneProgressResponse, error) {
	log.Printf("[QuestService] UpdateMainQuestSceneProgress: questSceneId=%d", req.QuestSceneId)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		engine.HandleMainQuestSceneProgress(user, req.QuestSceneId)
	})
	if err != nil {
		return nil, fmt.Errorf("quest update main quest scene progress: %w", err)
	}

	return &pb.UpdateMainQuestSceneProgressResponse{}, nil
}

func (s *QuestServiceServer) StartMainQuest(ctx context.Context, req *pb.StartMainQuestRequest) (*pb.StartMainQuestResponse, error) {
	log.Printf("[QuestService] StartMainQuest: questId=%d isMainFlow=%v isReplayFlow=%v isBattleOnly=%v maxAutoOrbitCount=%d",
		req.QuestId, req.IsMainFlow, req.IsReplayFlow, req.IsBattleOnly, req.MaxAutoOrbitCount)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		if req.IsReplayFlow {
			engine.HandleQuestStartReplay(user, req.QuestId, req.IsBattleOnly, req.UserDeckNumber, nowMillis)
		} else {
			engine.HandleQuestStart(user, req.QuestId, req.IsBattleOnly, req.IsMainFlow, req.UserDeckNumber, nowMillis)
		}
		startAutoOrbit(user, model.QuestTypeMain, 0, req.QuestId, req.MaxAutoOrbitCount, nowMillis)
		addCageValues(user, req.CageMeasurableValues, nowMillis)
	})
	if err != nil {
		return nil, fmt.Errorf("quest start main quest: %w", err)
	}

	drops := engine.BattleDropRewards(req.QuestId)
	pbDrops := make([]*pb.BattleDropReward, len(drops))
	for i, d := range drops {
		pbDrops[i] = &pb.BattleDropReward{
			QuestSceneId:         d.QuestSceneId,
			BattleDropCategoryId: d.BattleDropCategoryId,
			BattleDropEffectId:   1,
		}
	}

	return &pb.StartMainQuestResponse{
		BattleDropReward: pbDrops,
	}, nil
}

func emptyAutoOrbitReward() *pb.QuestAutoOrbitResult {
	return &pb.QuestAutoOrbitResult{
		DropReward:               []*pb.QuestReward{},
		UserStatusCampaignReward: []*pb.QuestReward{},
	}
}

func autoOrbitDropsToProto(drops []store.AutoOrbitDropEntry) []*pb.QuestReward {
	out := make([]*pb.QuestReward, len(drops))
	for i, d := range drops {
		out[i] = &pb.QuestReward{
			PossessionType: d.PossessionType,
			PossessionId:   d.PossessionId,
			Count:          d.Count,
			IsAutoSale:     d.IsAutoSale,
		}
	}
	return out
}

func toProtoRewards(grants []questflow.RewardGrant) []*pb.QuestReward {
	if len(grants) == 0 {
		return []*pb.QuestReward{}
	}
	out := make([]*pb.QuestReward, len(grants))
	for i, g := range grants {
		out[i] = &pb.QuestReward{
			PossessionType: int32(g.PossessionType),
			PossessionId:   g.PossessionId,
			Count:          g.Count,
			IsAutoSale:     g.IsAutoSale,
		}
	}
	return out
}

func (s *QuestServiceServer) FinishMainQuest(ctx context.Context, req *pb.FinishMainQuestRequest) (*pb.FinishMainQuestResponse, error) {
	log.Printf("[QuestService] FinishMainQuest: questId=%d isMainFlow=%v isRetired=%v isAnnihilated=%v isAutoOrbit=%v storySkipType=%d",
		req.QuestId, req.IsMainFlow, req.IsRetired, req.IsAnnihilated, req.IsAutoOrbit, req.StorySkipType)

	nowMillis := gametime.NowMillis()
	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	var outcome questflow.FinishOutcome
	var endedDrops []store.AutoOrbitDropEntry
	var loopEnded bool
	stored, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		outcome = engine.HandleQuestFinish(user, req.QuestId, req.IsRetired, req.IsAnnihilated, nowMillis)
		endedDrops, loopEnded = finishAutoOrbit(user, req.IsAutoOrbit, req.IsRetired, req.IsAnnihilated, model.QuestTypeMain, 0, req.QuestId, nowMillis, outcome.DropRewards)
		if req.IsAnnihilated {
			store.AddPlayHistory(user, model.PlayHistoryTypePartyEliminated, 1, nowMillis)
		}
		if req.IsRetired {
			store.AddPlayHistory(user, model.PlayHistoryTypeQuestBattlesRetired, 1, nowMillis)
		}
	})
	if err != nil {
		return nil, status.Errorf(codes.Internal, "save quest result: %v", err) // Bunker: the game shows it failed
	}

	autoOrbitReward := emptyAutoOrbitReward()
	if loopEnded {
		autoOrbitReward.DropReward = autoOrbitDropsToProto(endedDrops)
	}

	if engine.OpensResultWindow(&stored, req.QuestId, req.IsReplayFlow) { // Bunker: the small window holds twelve icons (bunker_result_window.go)
		outcome = questflow.FitResultWindow(outcome, s.holder.Get().Material.All)
	}

	return &pb.FinishMainQuestResponse{
		DropReward:                      toProtoRewards(outcome.DropRewards),
		FirstClearReward:                toProtoRewards(outcome.FirstClearRewards),
		MissionClearReward:              toProtoRewards(outcome.MissionClearRewards),
		MissionClearCompleteReward:      toProtoRewards(outcome.MissionClearCompleteRewards),
		AutoOrbitResult:                 []*pb.QuestReward{},
		IsBigWin:                        outcome.IsBigWin,
		BigWinClearedQuestMissionIdList: outcome.BigWinClearedQuestMissionIds,
		ReplayFlowFirstClearReward:      toProtoRewards(outcome.ReplayFlowFirstClearRewards),
		UserStatusCampaignReward:        []*pb.QuestReward{},
		AutoOrbitReward:                 autoOrbitReward,
	}, nil
}

func (s *QuestServiceServer) RestartMainQuest(ctx context.Context, req *pb.RestartMainQuestRequest) (*pb.RestartMainQuestResponse, error) {
	log.Printf("[QuestService] RestartMainQuest: questId=%d isMainFlow=%v", req.QuestId, req.IsMainFlow)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	var deckNumber int32
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		engine.HandleQuestRestart(user, req.QuestId, gametime.NowMillis())
		deckNumber = user.Quests[req.QuestId].UserDeckNumber
	})
	if err != nil {
		return nil, fmt.Errorf("quest restart main quest: %w", err)
	}

	drops := engine.BattleDropRewards(req.QuestId)
	pbDrops := make([]*pb.BattleDropReward, len(drops))
	for i, d := range drops {
		pbDrops[i] = &pb.BattleDropReward{
			QuestSceneId:         d.QuestSceneId,
			BattleDropCategoryId: d.BattleDropCategoryId,
			BattleDropEffectId:   1,
		}
	}

	return &pb.RestartMainQuestResponse{
		BattleDropReward: pbDrops,
		DeckNumber:       deckNumber,
	}, nil
}

func (s *QuestServiceServer) FinishAutoOrbit(ctx context.Context, req *emptypb.Empty) (*pb.FinishAutoOrbitResponse, error) {
	log.Printf("[QuestService] FinishAutoOrbit")
	userId := CurrentUserId(ctx, s.users, s.sessions)
	var drops []store.AutoOrbitDropEntry
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		drops = consumeAutoOrbitRewards(user)
	})
	if err != nil {
		return nil, fmt.Errorf("quest finish auto orbit: %w", err)
	}
	pbDrops := make([]*pb.QuestReward, len(drops))
	for i, d := range drops {
		pbDrops[i] = &pb.QuestReward{
			PossessionType: d.PossessionType,
			PossessionId:   d.PossessionId,
			Count:          d.Count,
		}
	}
	return &pb.FinishAutoOrbitResponse{
		AutoOrbitResult: []*pb.QuestReward{},
		AutoOrbitReward: &pb.QuestAutoOrbitResult{
			DropReward:               pbDrops,
			UserStatusCampaignReward: []*pb.QuestReward{},
		},
	}, nil
}

func (s *QuestServiceServer) SkipQuest(ctx context.Context, req *pb.SkipQuestRequest) (*pb.SkipQuestResponse, error) {
	log.Printf("[QuestService] SkipQuest: questId=%d skipCount=%d useEffectItems=%d", req.QuestId, req.SkipCount, len(req.UseEffectItem))

	nowMillis := gametime.NowMillis()
	cat := s.holder.Get()
	userId := CurrentUserId(ctx, s.users, s.sessions)
	var outcome questflow.FinishOutcome
	var skipErr error
	if _, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		outcome, skipErr = skipQuests(cat, user, req.UseEffectItem, []*pb.SkipQuestInfo{{QuestId: req.QuestId, QuestType: req.QuestType, QuestChapterId: req.QuestChapterId, SkipCount: req.SkipCount}}, req.UserDeckNumber, nowMillis)
	}); err != nil {
		return nil, err
	}
	if skipErr != nil {
		log.Printf("[QuestService] SkipQuest refused: %v", skipErr)
		return nil, status.Error(codes.FailedPrecondition, skipErr.Error())
	}
	drops := outcome.DropRewards

	return &pb.SkipQuestResponse{
		DropReward:               toProtoRewards(drops),
		UserStatusCampaignReward: []*pb.QuestReward{},
	}, nil
}

// Bunker: upstream's skip path (CheckQuestSkip, its own SkipQuestBulk and
// APBError codes such as NotEnoughStamina) is not used: Bunker's SkipQuestBulk
// (bunker_handlers.go) and its skip mods go through this function.

// skipQuests runs one skip request on a copy of the save and keeps it only if
// every part succeeds: the stamina items used with it (consumed and their
// effects applied, as ConsumableItemService.UseEffectItem does), then each
// quest's skips. A refused skip leaves the save untouched.
func skipQuests(cat *runtime.Catalogs, user *store.UserState, items []*pb.UseEffectItem, quests []*pb.SkipQuestInfo, deckNumber int32, nowMillis int64) (questflow.FinishOutcome, error) {
	trial := store.CloneUserState(*user)
	for _, item := range items {
		if item.Count <= 0 {
			return questflow.FinishOutcome{}, questflow.ErrSkipRefused
		}
		if have := trial.ConsumableItems[item.ConsumableItemId]; have < item.Count {
			return questflow.FinishOutcome{}, fmt.Errorf("%w: consumable item %d: have %d, use %d", questflow.ErrSkipRefused, item.ConsumableItemId, have, item.Count)
		}
		useEffectItem(cat, &trial, item.ConsumableItemId, item.Count, nowMillis)
	}
	var total questflow.FinishOutcome
	for _, q := range quests {
		outcome, err := cat.QuestHandler.HandleQuestSkip(&trial, q.QuestId, q.QuestChapterId, q.SkipCount, deckNumber, nowMillis)
		if err != nil {
			return questflow.FinishOutcome{}, err
		}
		total.DropRewards = append(total.DropRewards, outcome.DropRewards...)
	}
	*user = trial
	return total, nil
}

func (s *QuestServiceServer) SetRoute(ctx context.Context, req *pb.SetRouteRequest) (*pb.SetRouteResponse, error) {
	log.Printf("[QuestService] SetRoute: mainQuestRouteId=%d", req.MainQuestRouteId)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		user.MainQuest.CurrentMainQuestRouteId = req.MainQuestRouteId
		user.MainQuest.LatestVersion = gametime.NowMillis()
		if seasonId, ok := engine.SeasonIdByRouteId[req.MainQuestRouteId]; ok {
			user.MainQuest.MainQuestSeasonId = seasonId
		}
		now := gametime.NowMillis()
		user.PortalCageStatus.IsCurrentProgress = false
		user.PortalCageStatus.LatestVersion = now
		if user.SideStoryActiveProgress.CurrentSideStoryQuestId != 0 {
			user.SideStoryActiveProgress = store.SideStoryActiveProgress{
				LatestVersion: now,
			}
		}
	})
	if err != nil {
		return nil, fmt.Errorf("quest set route: %w", err)
	}

	return &pb.SetRouteResponse{}, nil
}

func (s *QuestServiceServer) SetQuestSceneChoice(ctx context.Context, req *pb.SetQuestSceneChoiceRequest) (*pb.SetQuestSceneChoiceResponse, error) {
	log.Printf("[QuestService] SetQuestSceneChoice: questSceneId=%d choiceNumber=%d questFlowType=%d",
		req.QuestSceneId, req.ChoiceNumber, req.QuestFlowType)

	engine := s.holder.Get().QuestHandler
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()

	known := false
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		known = engine.HandleSceneChoice(user, req.QuestSceneId, model.QuestFlowType(req.QuestFlowType), req.ChoiceNumber, nowMillis)
	})
	if err != nil {
		return nil, fmt.Errorf("quest set quest scene choice: %w", err)
	}
	if !known {
		return nil, APBError(ctx, model.ScreenTransitionTypeStay, model.NetworkMessageCodeProcessFailed)
	}

	return &pb.SetQuestSceneChoiceResponse{}, nil
}

// ResetLimitContentQuestProgress starts a Recollections of Dusk run over. The
// client (Story.OnResetSideStoryProgressAsync) sends its RequestPlayChapterId
// and RequestPlayQuestId: a side story quest (one difficulty run) or a quest
// of the run. The run's three quests are reset, with the chapter's deck locks.
func (s *QuestServiceServer) ResetLimitContentQuestProgress(ctx context.Context, req *pb.ResetLimitContentQuestProgressRequest) (*pb.ResetLimitContentQuestProgressResponse, error) {
	log.Printf("[QuestService] ResetLimitContentQuestProgress: eventQuestChapterId=%d questId=%d",
		req.EventQuestChapterId, req.QuestId)

	cat := s.holder.Get()
	engine := cat.QuestHandler
	// A reset can identify a run by its parent story or any child fight.
	// Resolve both before clearing anything, including chapter-wide deck locks.
	chapter, story := req.EventQuestChapterId, int32(0)
	var quests []int32
	if cat.SideStory != nil {
		for id, info := range cat.SideStory.QuestById {
			if len(info.Quests) == 0 || (id != req.QuestId && !slices.Contains(info.Quests, req.QuestId)) {
				continue
			}
			ch := cat.SideStory.ChapterByEventQuestId[info.Quests[0]]
			if ch <= 0 || (req.EventQuestChapterId != 0 && ch != req.EventQuestChapterId) {
				continue
			}
			if story != 0 {
				return nil, status.Error(codes.FailedPrecondition, "ambiguous side story")
			}
			chapter, story, quests = ch, id, info.Quests
		}
	}
	if story == 0 && engine.LimitContent != nil {
		if seq := engine.LimitContent.SequenceByQuestId[req.QuestId]; seq != nil && seq.EventQuestChapterId == chapter {
			quests = seq.QuestIds
		}
	}
	if chapter <= 0 || len(quests) == 0 {
		return nil, status.Error(codes.InvalidArgument, "unknown limit content run or chapter")
	}
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		if old, exists := user.SideStoryQuests[story]; exists && (old.HeadSideStoryQuestSceneId != 0 || old.SideStoryQuestStateType != model.SideStoryQuestStateUnknown) {
			user.SideStoryQuests[story] = store.SideStoryQuestProgress{
				HeadSideStoryQuestSceneId: 0,
				SideStoryQuestStateType:   model.SideStoryQuestStateUnknown,
				LatestVersion:             nowMillis,
			}
		}

		engine.ResetLimitContentRun(user, chapter, quests)

		if cur := user.SideStoryActiveProgress.CurrentSideStoryQuestId; cur != 0 && (cur == story || slices.Contains(quests, cur)) {
			user.SideStoryActiveProgress = store.SideStoryActiveProgress{
				LatestVersion: nowMillis,
			}
		}
	})
	if err != nil {
		return nil, fmt.Errorf("quest reset limit content quest progress: %w", err)
	}

	return &pb.ResetLimitContentQuestProgressResponse{}, nil
}

func (s *QuestServiceServer) SetAutoSaleSetting(ctx context.Context, req *pb.SetAutoSaleSettingRequest) (*pb.SetAutoSaleSettingResponse, error) {
	log.Printf("[QuestService] SetAutoSaleSetting: items=%d", len(req.AutoSaleSettingItem))

	userId := CurrentUserId(ctx, s.users, s.sessions)
	var before store.UserState
	catalog := missions.Current()
	after, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		// LoadUser presents time upgrades and linked reruns to the client.
		store.LinkQuests(user)
		before = store.CloneUserState(*user)
		user.AutoSaleSettings = make(map[int32]store.AutoSaleSettingState, len(req.AutoSaleSettingItem))
		for itemType, itemValue := range req.AutoSaleSettingItem {
			user.AutoSaleSettings[itemType] = store.AutoSaleSettingState{
				PossessionAutoSaleItemType:  itemType,
				PossessionAutoSaleItemValue: itemValue,
			}
		}
		if catalog != nil {
			now := gametime.NowMillis()
			catalog.Track(&before, user, pb.QuestService_SetAutoSaleSetting_FullMethodName, req, now)
			OpenLimitedOffers(user, now)
		}
	})
	if err != nil {
		return nil, status.Errorf(codes.Internal, "save memoir sale settings: %v", err) // Bunker: the game shows it failed
	}

	changed := userdata.ChangedTables(&before, &after)
	if len(changed) == 0 {
		return &pb.SetAutoSaleSettingResponse{}, nil
	}
	return &pb.SetAutoSaleSettingResponse{DiffUserData: userdata.ComputeDelta(&before, &after, changed)}, nil
}
