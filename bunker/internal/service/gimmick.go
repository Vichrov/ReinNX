package service

import (
	"context"
	"fmt"
	"log"
	"slices"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"
	"lunar-tear/server/internal/userdata"

	emptypb "google.golang.org/protobuf/types/known/emptypb"
)

type GimmickServiceServer struct {
	pb.UnimplementedGimmickServiceServer
	users    store.UserRepository
	sessions store.SessionRepository
	holder   *runtime.Holder
}

func NewGimmickServiceServer(users store.UserRepository, sessions store.SessionRepository, holder *runtime.Holder) *GimmickServiceServer {
	return &GimmickServiceServer{users: users, sessions: sessions, holder: holder}
}

func (s *GimmickServiceServer) UpdateSequence(ctx context.Context, req *pb.UpdateSequenceRequest) (*pb.UpdateSequenceResponse, error) {
	log.Printf("[GimmickService] UpdateSequence: scheduleId=%d sequenceId=%d",
		req.GimmickSequenceScheduleId, req.GimmickSequenceId)
	userId := CurrentUserId(ctx, s.users, s.sessions)
	key := store.GimmickSequenceKey{
		GimmickSequenceScheduleId: req.GimmickSequenceScheduleId,
		GimmickSequenceId:         req.GimmickSequenceId,
	}
	diff, err := ensureGimmickSequence(s.users, userId, key)
	if err != nil {
		return nil, fmt.Errorf("gimmick update sequence: %w", err)
	}
	return &pb.UpdateSequenceResponse{DiffUserData: diff}, nil
}

// gimmickSequenceWriter writes one sequence row without loading the save
// (sqlite.SQLiteStore.EnsureGimmickSequence).
type gimmickSequenceWriter interface {
	EnsureGimmickSequence(userId int64, scheduleId, sequenceId int32, maxRows int) (added, ok bool, err error)
}

// ensureGimmickSequence adds the sequence row if the save lacks it and returns
// the game's diff for it (none when it was there). The game sends
// UpdateSequence for each sequence while a map loads, dozens at a time; going
// through UpdateUser and the diff and mission interceptors loaded the whole
// save about five times per call. Only a save at the row cap, or a store
// without the one-row write, takes the full update. From the
// JCalandre/lunar-tear fork; the interceptors skip this method
// (handlerDiffsItself).
func ensureGimmickSequence(users store.UserRepository, userId int64, key store.GimmickSequenceKey) (map[string]*pb.DiffData, error) {
	const table = "IUserGimmickSequence"
	if w, ok := users.(gimmickSequenceWriter); ok {
		added, ok, err := w.EnsureGimmickSequence(userId, key.GimmickSequenceScheduleId, key.GimmickSequenceId, masterdata.MaxUserGimmickRows)
		if err != nil {
			return nil, err
		}
		if ok {
			if !added {
				return nil, nil
			}
			before := store.UserState{UserId: userId, Gimmick: store.GimmickState{Sequences: map[store.GimmickSequenceKey]store.GimmickSequenceState{}}}
			after := before
			after.Gimmick.Sequences = map[store.GimmickSequenceKey]store.GimmickSequenceState{key: {Key: key}}
			return userdata.ComputeDelta(&before, &after, []string{table}), nil
		}
	}
	var before store.UserState
	after, err := users.UpdateUser(userId, func(user *store.UserState) {
		before = store.CloneUserState(*user)
		sequence := user.Gimmick.Sequences[key]
		sequence.Key = key
		user.Gimmick.Sequences[key] = sequence
	})
	if err != nil {
		return nil, err
	}
	if !slices.Contains(userdata.ChangedTables(&before, &after), table) {
		return nil, nil
	}
	return userdata.ComputeDelta(&before, &after, []string{table}), nil
}

func (s *GimmickServiceServer) UpdateGimmickProgress(ctx context.Context, req *pb.UpdateGimmickProgressRequest) (*pb.UpdateGimmickProgressResponse, error) {
	log.Printf("[GimmickService] UpdateGimmickProgress: scheduleId=%d sequenceId=%d gimmickId=%d ornamentIndex=%d progressValueBit=%d flowType=%d",
		req.GimmickSequenceScheduleId, req.GimmickSequenceId, req.GimmickId, req.GimmickOrnamentIndex, req.ProgressValueBit, req.FlowType)
	userId := CurrentUserId(ctx, s.users, s.sessions)
	cat := s.holder.Get()

	var ornamentRewards []*pb.GimmickReward
	var sequenceCleared bool
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		// Unlock starts tracking a report. A tap can pay it only once all
		// its conditions hold, before changing even the ornament's bit.
		if !cat.Gimmick.CanClaimStory(user, req.GimmickSequenceScheduleId, req.GimmickSequenceId,
			req.GimmickId, req.GimmickOrnamentIndex, gametime.NowMillis()) {
			return
		}
		// The game offers a gimmick only once its own release condition holds
		// (the 28 Lost Archives, released by finding another), so a claim is
		// granted. Refusing when this server's reading of the condition
		// disagreed left Lost Archives in the Cage that could not be claimed.
		if !cat.Gimmick.GimmickReleased(*user, req.GimmickId) {
			log.Printf("[GimmickService] UpdateGimmickProgress: gimmick %d claimed before its release condition holds here; granted, as the game offered it", req.GimmickId)
		}
		nowMillis := gametime.NowMillis()
		if req.GimmickId == masterdata.RoomDropID {
			key := masterdata.RoomDropKey
			if req.GimmickSequenceScheduleId != key.GimmickSequenceScheduleId || req.GimmickSequenceId != key.GimmickSequenceId ||
				req.GimmickOrnamentIndex != key.GimmickOrnamentIndex || cat.PortalCageFruit == nil {
				return
			}
			if n := cat.PortalCageFruit.Stock(*user, nowMillis); n > 0 {
				ornamentRewards = lostItemDraws(user, cat.QuestHandler.Granter, cat.Gimmick.GimmickType(req.GimmickId), n, nowMillis)
				masterdata.CollectRoomDrop(user, nowMillis)
			}
			return
		}
		progressKey := store.GimmickKey{
			GimmickSequenceScheduleId: req.GimmickSequenceScheduleId,
			GimmickSequenceId:         req.GimmickSequenceId,
			GimmickId:                 req.GimmickId,
		}
		progress := user.Gimmick.Progress[progressKey]
		progress.Key = progressKey
		progress.StartDatetime = nowMillis

		ornamentKey := store.GimmickOrnamentKey{
			GimmickSequenceScheduleId: req.GimmickSequenceScheduleId,
			GimmickSequenceId:         req.GimmickSequenceId,
			GimmickId:                 req.GimmickId,
			GimmickOrnamentIndex:      req.GimmickOrnamentIndex,
		}
		ornament, tapped := user.Gimmick.OrnamentProgress[ornamentKey]
		before := ornament // Bunker: the pile's last tap (bunker_lost_items.go)
		ornament.Key = ornamentKey
		ornament.ProgressValueBit = req.ProgressValueBit
		ornament.BaseDatetime = nowMillis
		user.Gimmick.OrnamentProgress[ornamentKey] = ornament

		// Per-type branches:
		//   * Report (type 9, "Hidden Stories")            — mark gimmick + sequence
		//     cleared, grant SequenceRewards (ImportantItem type 3, library reads it).
		//   * MapOnlyCageTreasureHunt (type 7, "Hidden Black Birds") — same as Report
		//     but the per-tap reward also comes back from m_cage_ornament_reward via
		//     GimmickOrnamentViewId.
		//   * CageMemory (type 10, "Lost Archives")        — resolve an ImportantItem
		//     (type 4) from the gimmick's monitor texture and grant it. IsGimmickCleared
		//     stays false (matches original userdata; only ornament progress flips).
		//   * CageTreasureHunt / CageIntervalDropItem*     — a Cage ornament reward
		//     per tap (cageDrop); the real per-gimmick source is not in master data.
		switch cat.Gimmick.GimmickType(req.GimmickId) {
		case model.GimmickTypeReport:
			progress.IsGimmickCleared = true
			sequenceCleared = markSequenceClearedOnce(user, cat, req.GimmickSequenceScheduleId, req.GimmickSequenceId, nowMillis)

		case model.GimmickTypeMapOnlyCageTreasureHunt:
			r, ok := cat.Gimmick.HiddenBirdReward(req.GimmickId, req.GimmickOrnamentIndex)
			if !ok {
				log.Printf("[GimmickService] UpdateGimmickProgress: hidden-bird %d ornament %d has no reward mapping, skipping",
					req.GimmickId, req.GimmickOrnamentIndex)
				break
			}
			// Each hidden Black Bird pays once: a repeated tap of a found one
			// only re-marks it (Lunar Tear 3bea489).
			if !tapped {
				cat.QuestHandler.Granter.GrantFull(user, model.PossessionType(r.PossessionType), r.PossessionId, r.Count, nowMillis)
				ornamentRewards = append(ornamentRewards, &pb.GimmickReward{
					PossessionType: r.PossessionType,
					PossessionId:   r.PossessionId,
					Count:          r.Count,
				})
			}
			progress.IsGimmickCleared = true
			sequenceCleared = markSequenceClearedOnce(user, cat, req.GimmickSequenceScheduleId, req.GimmickSequenceId, nowMillis)

		case model.GimmickTypeCageMemory:
			itemId, ok := cat.Gimmick.CageMemoryImportantItem(req.GimmickId)
			if !ok {
				log.Printf("[GimmickService] UpdateGimmickProgress: cage memory %d has no important-item mapping, skipping grant",
					req.GimmickId)
				break
			}
			if _, owned := user.ImportantItems[itemId]; owned {
				break
			}
			cat.QuestHandler.Granter.GrantFull(user, model.PossessionTypeImportantItem, itemId, 1, nowMillis)
			ornamentRewards = append(ornamentRewards, &pb.GimmickReward{
				PossessionType: int32(model.PossessionTypeImportantItem),
				PossessionId:   itemId,
				Count:          1,
			})

		case model.GimmickTypeCageTreasureHunt,
			model.GimmickTypeCageIntervalDropItem,
			model.GimmickTypeMapOnlyCageIntervalDrop:
			// Per-tap drops with no per-gimmick reward in master data:
			//   * type 1 — "Fickle Black Birds" in the cage
			//   * type 2 — "Lost Items" in the cage
			//   * type 8 — Lost Items (map variant)
			// cageDrop draws from the Cage's ornament rewards instead.
			// Bunker: a Lost Items pile pays each item it holds (bunker_lost_items.go).
			interval, piled := gimmickIntervals()[req.GimmickId]
			draws := lostItemPile(interval, piled, before, tapped, nowMillis)
			ornamentRewards = append(ornamentRewards, lostItemDraws(user, cat.QuestHandler.Granter, cat.Gimmick.GimmickType(req.GimmickId), draws, nowMillis)...)
		}
		user.Gimmick.Progress[progressKey] = progress
	})
	if err != nil {
		return nil, fmt.Errorf("gimmick update gimmick progress: %w", err)
	}

	var clearReward []*pb.GimmickReward
	if sequenceCleared {
		for _, r := range cat.Gimmick.SequenceRewards(req.GimmickSequenceId) {
			clearReward = append(clearReward, &pb.GimmickReward{
				PossessionType: r.PossessionType,
				PossessionId:   r.PossessionId,
				Count:          r.Count,
			})
		}
	}
	return &pb.UpdateGimmickProgressResponse{
		GimmickOrnamentReward:      ornamentRewards,
		IsSequenceCleared:          sequenceCleared,
		GimmickSequenceClearReward: clearReward,
	}, nil
}

func markSequenceClearedOnce(user *store.UserState, cat *runtime.Catalogs, scheduleId, sequenceId int32, nowMillis int64) bool {
	seqKey := store.GimmickSequenceKey{
		GimmickSequenceScheduleId: scheduleId,
		GimmickSequenceId:         sequenceId,
	}
	sequence := user.Gimmick.Sequences[seqKey]
	sequence.Key = seqKey
	defer func() { user.Gimmick.Sequences[seqKey] = sequence }()

	if sequence.IsGimmickSequenceCleared {
		return false
	}
	sequence.IsGimmickSequenceCleared = true
	sequence.ClearDatetime = nowMillis
	for _, r := range cat.Gimmick.SequenceRewards(sequenceId) {
		cat.QuestHandler.Granter.GrantFull(user, model.PossessionType(r.PossessionType), r.PossessionId, r.Count, nowMillis)
	}
	return true
}

func (s *GimmickServiceServer) InitSequenceSchedule(ctx context.Context, _ *emptypb.Empty) (*pb.InitSequenceScheduleResponse, error) {
	log.Printf("[GimmickService] InitSequenceSchedule")
	userId := CurrentUserId(ctx, s.users, s.sessions)
	now := gametime.NowMillis()
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		eligible := s.holder.Get().Gimmick.ActiveScheduleKeys(*user, now)
		pruned, added := syncSequenceSchedules(user, eligible)
		if pruned > 0 || added > 0 {
			log.Printf("[GimmickService] InitSequenceSchedule: pruned %d stale, added %d sequences (total %d, eligible %d, cap %d)",
				pruned, added, len(user.Gimmick.Sequences), len(eligible), masterdata.MaxUserGimmickRows)
		}
	})
	if err != nil {
		return nil, fmt.Errorf("gimmick init sequence schedule: %w", err)
	}
	return &pb.InitSequenceScheduleResponse{}, nil
}

func (s *GimmickServiceServer) Unlock(ctx context.Context, req *pb.UnlockRequest) (*pb.UnlockResponse, error) {
	log.Printf("[GimmickService] Unlock: gimmickKeys=%d", len(req.GimmickKey))
	userId := CurrentUserId(ctx, s.users, s.sessions)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		for _, item := range req.GimmickKey {
			key := store.GimmickKey{
				GimmickSequenceScheduleId: item.GimmickSequenceScheduleId,
				GimmickSequenceId:         item.GimmickSequenceId,
				GimmickId:                 item.GimmickId,
			}
			unlock := user.Gimmick.Unlocks[key]
			unlock.Key = key
			unlock.IsUnlocked = true
			user.Gimmick.Unlocks[key] = unlock
		}
	})
	if err != nil {
		return nil, fmt.Errorf("gimmick unlock: %w", err)
	}
	return &pb.UnlockResponse{}, nil
}

// syncSequenceSchedules gives each eligible schedule its first sequence when
// the save has none of the schedule's sequences, and drops the uncleared rows
// of schedules no longer eligible. Bunker: a schedule is one row at the step
// the player has reached, as the live game kept it (an official dump has one
// row per schedule, a Hidden Story at its last, cleared step). Matching the
// first step exactly re-added it beside the cleared step and reopened every
// Hidden Story on cleared maps (tester report, re[in]comp 1.6); a schedule's
// later, uncleared step was dropped as not eligible.
func syncSequenceSchedules(user *store.UserState, eligible []store.GimmickSequenceKey) (pruned, added int) {
	first := make(map[int32]int32, len(eligible))
	for _, key := range eligible {
		first[key.GimmickSequenceScheduleId] = key.GimmickSequenceId
	}
	later := map[int32]bool{} // schedules with a row past their first step
	for key := range user.Gimmick.Sequences {
		if f, ok := first[key.GimmickSequenceScheduleId]; ok && key.GimmickSequenceId != f {
			later[key.GimmickSequenceScheduleId] = true
		}
	}
	for key, entry := range user.Gimmick.Sequences {
		if entry.IsGimmickSequenceCleared {
			continue
		}
		f, ok := first[key.GimmickSequenceScheduleId]
		if ok && (key.GimmickSequenceId != f || !later[key.GimmickSequenceScheduleId]) {
			continue
		}
		delete(user.Gimmick.Sequences, key)
		pruned++
	}
	have := make(map[int32]bool, len(user.Gimmick.Sequences))
	for key := range user.Gimmick.Sequences {
		have[key.GimmickSequenceScheduleId] = true
	}
	for _, key := range eligible {
		if len(user.Gimmick.Sequences) >= masterdata.MaxUserGimmickRows {
			break
		}
		if !have[key.GimmickSequenceScheduleId] {
			user.Gimmick.Sequences[key] = store.GimmickSequenceState{Key: key}
			have[key.GimmickSequenceScheduleId] = true
			added++
		}
	}
	return pruned, added
}
