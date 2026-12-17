package service

import (
	"context"
	"log"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"
)

type CharacterServiceServer struct {
	pb.UnimplementedCharacterServiceServer
	users    store.UserRepository
	sessions store.SessionRepository
	holder   *runtime.Holder
}

func NewCharacterServiceServer(users store.UserRepository, sessions store.SessionRepository, holder *runtime.Holder) *CharacterServiceServer {
	return &CharacterServiceServer{users: users, sessions: sessions, holder: holder}
}

func (s *CharacterServiceServer) Rebirth(ctx context.Context, req *pb.RebirthRequest) (*pb.RebirthResponse, error) {
	log.Printf("[CharacterService] Rebirth: characterId=%d rebirthCount=%d", req.CharacterId, req.RebirthCount)

	cat := s.holder.Get()
	catalog := cat.CharacterRebirth
	config := cat.GameConfig
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()

	stepGroupId, ok := catalog.StepGroupByCharacterId[req.CharacterId]
	if !ok {
		log.Printf("[CharacterService] Rebirth: no step group for characterId=%d", req.CharacterId)
		return nil, status.Error(codes.FailedPrecondition, "character has no exaltation steps")
	}

	var applied bool
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		current := user.CharacterRebirths[req.CharacterId]
		currentCount := current.RebirthCount
		targetCount := currentCount + req.RebirthCount

		goldID := config.ConsumableItemIdForGold
		gold := int64(config.CharacterRebirthConsumeGold) * int64(req.RebirthCount)
		if req.RebirthCount <= 0 || targetCount <= currentCount || gold > int64(user.ConsumableItems[goldID]) {
			return
		}

		required := make(map[int32]int32)
		for count := currentCount; count < targetCount; count++ {
			step, ok := catalog.StepByGroupAndCount[masterdata.StepKey{GroupId: stepGroupId, BeforeRebirthCount: count}]
			if !ok {
				return
			}
			materials, ok := catalog.MaterialsByGroupId[step.CharacterRebirthMaterialGroupId]
			if !ok && step.CharacterRebirthMaterialGroupId != 0 {
				return
			}
			for _, mat := range materials {
				if mat.Count > user.Materials[mat.MaterialId]-required[mat.MaterialId] {
					return
				}
				required[mat.MaterialId] += mat.Count
			}
		}

		user.ConsumableItems[goldID] -= int32(gold)
		for id, count := range required {
			user.Materials[id] -= count
			if user.Materials[id] == 0 {
				delete(user.Materials, id)
			}
		}
		applied = true

		log.Printf("[CharacterService] Rebirth: characterId=%d count %d -> %d", req.CharacterId, currentCount, targetCount)
		user.CharacterRebirths[req.CharacterId] = store.CharacterRebirthState{
			CharacterId:   req.CharacterId,
			RebirthCount:  targetCount,
			LatestVersion: nowMillis,
		}
	})
	if err != nil {
		log.Printf("[CharacterService] Rebirth error: %v", err)
		return nil, err
	}

	if !applied {
		return nil, status.Error(codes.FailedPrecondition, "exaltation steps or payment unavailable")
	}
	return &pb.RebirthResponse{}, nil
}
