package main

import (
	"context"
	"fmt"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"
	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/interceptor"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/service"
	"lunar-tear/server/internal/store"
	"reflect"
	"strings"
)

type method struct {
	server any
	desc   grpc.MethodDesc
}
type engine struct {
	holder *runtime.Holder
	db     *repo
	api    map[string]method
	chain  grpc.UnaryServerInterceptor
	save   func([]byte) error
}

func (e *engine) RegisterService(d *grpc.ServiceDesc, server any) {
	for _, m := range d.Methods {
		path := "/" + d.ServiceName + "/" + m.MethodName
		if _, ok := e.api[path]; ok {
			panic("duplicate " + path)
		}
		e.api[path] = method{server, m}
	}
}
func makeEngine(db *repo, h *runtime.Holder, save func([]byte) error) *engine {
	service.InitBunker(h)
	service.SetPanelUsers(db)
	service.SetWebUsers(db)
	e := &engine{holder: h, db: db, api: map[string]method{}, save: save}
	registerServices(e, "127.0.0.1:8003", "http://127.0.0.1:8080", "", "master.bin.e", db, h, false)
	chain := []grpc.UnaryServerInterceptor{interceptor.Recover, interceptor.Platform, interceptor.NewDiffInterceptor(db, db), interceptor.NewMissionInterceptor(db, db), interceptor.ViewTimes, interceptor.TimeSync}
	e.chain = func(ctx context.Context, in any, info *grpc.UnaryServerInfo, last grpc.UnaryHandler) (any, error) {
		for i := len(chain) - 1; i >= 0; i-- {
			next, fn := last, chain[i]
			last = func(c context.Context, q any) (any, error) { return fn(c, q, info, next) }
		}
		return last(ctx, in)
	}
	return e
}

// Do not return error metadata via the successful diff path. It must
// survive rollback and preserve gRPC status, but never contain client data.
type clientFault struct {
	cause  error
	fields string
}

func (f *clientFault) Error() string              { return f.cause.Error() }
func (f *clientFault) GRPCStatus() *status.Status { return status.Convert(f.cause) }
func (f *clientFault) Unwrap() error              { return f.cause }
func (t *trailers) withFault(err error) error {
	var values []string
	for _, key := range []string{"x-apb-screen-transition-type", "x-apb-message-code", "x-apb-message-text-id"} {
		v := t.md.Get(key)
		if len(v) != 1 || len(v[0]) == 0 || len(v[0]) > 10 {
			return err
		}
		for _, c := range v[0] {
			if c < '0' || c > '9' {
				return err
			}
		}
		values = append(values, v[0])
	}
	if len(values[0]) != 1 {
		return err
	}
	return &clientFault{err, strings.Join(values, ",")}
}

type trailers struct {
	path string
	md   metadata.MD
}

func (t *trailers) Method() string                 { return t.path }
func (t *trailers) SetHeader(m metadata.MD) error  { return fmt.Errorf("no response headers") }
func (t *trailers) SendHeader(m metadata.MD) error { return t.SetHeader(m) }
func (t *trailers) SetTrailer(m metadata.MD) error { t.md = metadata.Join(t.md, m); return nil }
func (e *engine) call(path string, body []byte) (reply []byte, names string, err error) {
	before := e.db.u
	e.db.dirty = false
	defer func() {
		if v := recover(); v != nil {
			err = status.Errorf(codes.Internal, "dispatch: %v", v)
		}
		if err != nil {
			e.db.u = before
			reply = nil
			names = ""
		}
	}()
	if path == "@web" {
		reply, names, err = e.web(body)
	} else {
		reply, names, err = e.dispatch(path, body)
	}
	if err != nil {
		return nil, "", err
	}
	if len(reply) > 8<<20 || len(names) > 8192 {
		return nil, "", status.Error(codes.ResourceExhausted, "oversize reply")
	}
	if e.db.dirty && !reflect.DeepEqual(&before, &e.db.u) {
		// Old deltas can overwrite newer inventory when replayed. Keep the
		// result, but retire its diff as soon as another commit succeeds.
		u := &e.db.u
		for _, pair := range [][2]*store.NXReceipt{{&u.NXArena, &before.NXArena}, {&u.NXExplore, &before.NXExplore}, {&u.NXBegin, &before.NXBegin}, {&u.NXWave, &before.NXWave}, {&u.NXFinish, &before.NXFinish}, {&u.NXPack, &before.NXPack}} {
			current, prior := pair[0], pair[1]
			if current.Path != "" && *current == *prior {
				current.Stale = true
			}
		}
		raw, problem := saveBytes(u)
		if problem == nil && len(raw) > 16<<20 {
			return nil, "", status.Error(codes.ResourceExhausted, "snapshot exceeds reload limit")
		}
		if problem == nil {
			problem = e.save(raw)
		}
		if problem != nil {
			return nil, "", status.Errorf(codes.Internal, "save failed: %v", problem)
		}
	}
	return reply, names, nil
}

func (e *engine) dispatch(path string, body []byte) (reply []byte, names string, err error) {
	m, ok := e.api[path]
	if !ok || strings.Contains(path, "Facebook") || strings.Contains(path, "Apple") || strings.HasSuffix(path, "/GetBackupToken") {
		return nil, "", status.Error(codes.Unimplemented, "not an offline method")
	}
	if strings.HasSuffix(path, "/AcceptFriendRequest") || strings.HasSuffix(path, "/DeclineFriendRequest") {
		return nil, "", status.Error(codes.FailedPrecondition, "no remote requests offline")
	}
	tr := &trailers{path: path}
	ctx := grpc.NewContextWithServerTransportStream(metadata.NewIncomingContext(context.Background(), metadata.Pairs("x-apb-session-key", "local", "x-apb-os-type", "2", "x-apb-platform-type", "2", "x-apb-platform", "android")), tr)
	resp, err := m.desc.Handler(m.server, ctx, func(v interface{}) error {
		if problem := proto.Unmarshal(body, v.(proto.Message)); problem != nil {
			return status.Error(codes.InvalidArgument, problem.Error())
		}
		if err := e.checkInventory(v); err != nil {
			return err
		}
		// These upstream handlers panic on unknown rows. Fail before any mutation.
		cat := e.holder.Get()
		checkQuest := func(id int32) error {
			if _, ok := cat.QuestHandler.QuestById[id]; !ok {
				return status.Errorf(codes.NotFound, "quest %d missing from master", id)
			}
			return nil
		}
		switch req := v.(type) {
		case *pb.StartMainQuestRequest, *pb.FinishMainQuestRequest, *pb.RestartMainQuestRequest,
			*pb.StartEventQuestRequest, *pb.FinishEventQuestRequest, *pb.RestartEventQuestRequest,
			*pb.StartExtraQuestRequest, *pb.FinishExtraQuestRequest, *pb.RestartExtraQuestRequest:
			return checkQuest(req.(interface{ GetQuestId() int32 }).GetQuestId())
		case *pb.UpdateSequenceRequest:
			if req.GimmickSequenceScheduleId <= 0 || req.GimmickSequenceId <= 0 {
				return status.Error(codes.InvalidArgument, "invalid sequence")
			}
		case *pb.UpdateGimmickProgressRequest:
			if !cat.Gimmick.CanClaimStory(&e.db.u, req.GimmickSequenceScheduleId, req.GimmickSequenceId, req.GimmickId, req.GimmickOrnamentIndex, gametime.NowMillis()) {
				return status.Error(codes.FailedPrecondition, "story requirements not satisfied")
			}
		case *pb.SetRouteRequest:
			if _, ok := cat.QuestHandler.SeasonIdByRouteId[req.MainQuestRouteId]; !ok {
				return status.Error(codes.NotFound, "unknown story route")
			}
		case *pb.BuyRequest:
			if len(req.ShopItems) == 0 {
				return status.Error(codes.InvalidArgument, "empty basket")
			}
		case *pb.FinishWaveRequest:
			d := req.BattleDetail
			if req.ElapsedFrameCount < 0 || (d != nil && (d.CharacterDeathCount < 0 || d.MaxDamage < 0 || d.ComboCount < 0 || d.PlayerCostumeActiveSkillUsedCount < 0 || d.PlayerWeaponActiveSkillUsedCount < 0 || d.PlayerCompanionSkillUsedCount < 0 || d.CriticalCount < 0 || d.TotalRecoverPoint < 0)) {
				return status.Error(codes.InvalidArgument, "invalid wave statistics")
			}
		case *pb.SkipQuestRequest:
			if req.SkipCount <= 0 || req.SkipCount > 10000 {
				return status.Error(codes.InvalidArgument, "invalid skip count")
			}
			return checkQuest(req.QuestId)
		case *pb.SkipQuestBulkRequest:
			if len(req.SkipQuestInfo) == 0 {
				return status.Error(codes.InvalidArgument, "empty skip")
			}
			var total int64
			for _, q := range req.SkipQuestInfo {
				total += int64(q.SkipCount)
				if q.SkipCount <= 0 || total > 10000 {
					return status.Error(codes.InvalidArgument, "invalid bulk skip count")
				}
				if err := checkQuest(q.QuestId); err != nil {
					return err
				}
			}
		case *pb.UpdateMainFlowSceneProgressRequest, *pb.UpdateMainQuestSceneProgressRequest, *pb.UpdateReplayFlowSceneProgressRequest, *pb.UpdateExtraQuestSceneProgressRequest, *pb.UpdateEventQuestSceneProgressRequest, *pb.UpdateBigHuntQuestSceneProgressRequest:
			id := req.(interface{ GetQuestSceneId() int32 }).GetQuestSceneId()
			scene, ok := cat.QuestHandler.SceneById[id]
			if !ok {
				return status.Errorf(codes.NotFound, "scene %d missing from master", id)
			}
			return checkQuest(scene.QuestId)
		case *pb.StartBigHuntQuestRequest, *pb.RestartBigHuntQuestRequest, *pb.FinishBigHuntQuestRequest:
			id := req.(interface{ GetBigHuntQuestId() int32 }).GetBigHuntQuestId()
			q, ok := cat.BigHunt.QuestById[id]
			if !ok {
				return status.Errorf(codes.NotFound, "hunt %d missing from master", id)
			}
			return checkQuest(q.QuestId)
		case *pb.PurchaseGooglePlayStoreProductRequest:
			if key := req.PurchaseTransactionId; key == "" || (e.db.u.NXPurchasePending != key && e.db.u.NXPurchaseConfirmed != key) {
				return status.Error(codes.FailedPrecondition, "unknown local transaction")
			}
		case *pb.CreatePurchaseTransactionRequest:
			if _, ok := e.holder.Get().Shop.Items[req.ShopItemId]; !ok {
				return status.Error(codes.NotFound, "unknown shop item")
			}
		}
		return nil
	}, e.once)
	if err != nil {
		return nil, "", tr.withFault(err)
	}
	switch res := resp.(type) {
	case *pb.CreatePurchaseTransactionResponse:
		if res.PurchaseTransactionId == "" {
			return nil, "", status.Error(codes.Internal, "no transaction")
		}
		e.db.u.NXPurchasePending = res.PurchaseTransactionId
		e.db.dirty = true
	case *pb.PurchaseGooglePlayStoreProductResponse:
		var confirm pb.PurchaseGooglePlayStoreProductRequest
		if err := proto.Unmarshal(body, &confirm); err != nil {
			return nil, "", err
		}
		if confirm.PurchaseTransactionId == e.db.u.NXPurchasePending {
			e.db.u.NXPurchaseConfirmed = e.db.u.NXPurchasePending
			e.db.u.NXPurchasePending = ""
			e.db.u.NXPack = store.NXReceipt{}
			e.db.dirty = true
		}
	}
	reply, err = proto.MarshalOptions{Deterministic: true}.Marshal(resp.(proto.Message))
	if err != nil {
		return nil, "", err
	}
	names = strings.Join(tr.md.Get("x-apb-update-user-data-names"), ",")
	return reply, names, nil
}
