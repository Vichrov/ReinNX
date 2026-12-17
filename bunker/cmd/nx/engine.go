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
	"lunar-tear/server/internal/interceptor"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/service"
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
		raw, problem := saveBytes(&e.db.u)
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
		case *pb.UpdateMainFlowSceneProgressRequest, *pb.UpdateMainQuestSceneProgressRequest:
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
	}, e.chain)
	if err != nil {
		return nil, "", err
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
