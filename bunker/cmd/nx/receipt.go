package main

import (
	"context"
	"crypto/sha256"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/store"
	"strings"
)

// Only deduplicate operations with an observable lifetime. Consecutive Buy
// and Draw messages can be identical legitimate purchases. Never coalesce them.
func (e *engine) once(ctx context.Context, req any, info *grpc.UnaryServerInfo, handler grpc.UnaryHandler) (any, error) {
	u := &e.db.u
	var receipt *store.NXReceipt
	switch req.(type) {
	case *pb.StartExploreRequest, *pb.FinishExploreRequest:
		receipt = &u.NXExplore
	case *pb.RetireExploreRequest:
		u.NXExplore = store.NXReceipt{}
	case *pb.StartBattleRequest, *pb.FinishBattleRequest:
		receipt = &u.NXArena
	case *pb.StartWaveRequest:
		// Do not consume the entry cost again on an immediate start retry.
		receipt = &u.NXBegin
	case *pb.StartMainQuestRequest, *pb.RestartMainQuestRequest, *pb.StartExtraQuestRequest, *pb.RestartExtraQuestRequest, *pb.StartEventQuestRequest, *pb.RestartEventQuestRequest, *pb.StartBigHuntQuestRequest, *pb.RestartBigHuntQuestRequest:
		receipt = &u.NXBegin
	case *pb.FinishMainQuestRequest, *pb.FinishExtraQuestRequest, *pb.FinishEventQuestRequest, *pb.FinishBigHuntQuestRequest:
		receipt = &u.NXFinish
	case *pb.FinishWaveRequest:
		receipt = &u.NXWave
	case *pb.CreatePurchaseTransactionRequest:
		receipt = &u.NXPack
	}
	if receipt == nil {
		return e.chain(ctx, req, info, handler)
	}
	// Generated methods decode a fresh object. Ignore the transport token only
	// for the fingerprint and put it back before entering the real handler.
	m := req.(proto.Message).ProtoReflect()
	var restoreToken func()
	vt := m.Descriptor().Fields().ByNumber(200)
	if vt != nil && vt.Name() == "vt" && m.Has(vt) {
		value := m.Get(vt)
		m.Clear(vt)
		restoreToken = func() { m.Set(vt, value) }
	}
	b, err := proto.MarshalOptions{Deterministic: true}.Marshal(m.Interface())
	if restoreToken != nil {
		restoreToken()
	}
	if err != nil {
		return nil, status.Error(codes.InvalidArgument, err.Error())
	}
	digest := sha256.Sum256(b)
	path := info.FullMethod
	if receipt.Path == path && receipt.Digest == digest && !(receipt == &u.NXBegin && receipt.Stale) {
		if receipt.Omitted {
			return nil, status.Error(codes.AlreadyExists, "already committed; refresh user data")
		}
		typ, err := protoregistry.GlobalTypes.FindMessageByName(protoreflect.FullName(receipt.ResponseType))
		if err != nil {
			return nil, status.Error(codes.Internal, "unknown receipt type")
		}
		out := typ.New()
		if err := proto.Unmarshal([]byte(receipt.Payload), out.Interface()); err != nil {
			return nil, status.Error(codes.DataLoss, "invalid receipt")
		}
		if receipt.Stale {
			if fd := out.Descriptor().Fields().ByNumber(99); fd != nil && fd.Name() == "diffUserData" {
				out.Clear(fd)
			}
		} else if receipt.Names != "" {
			for _, name := range strings.Split(receipt.Names, ",") {
				grpc.SetTrailer(ctx, metadata.Pairs("x-apb-update-user-data-names", name))
			}
		}
		return out.Interface(), nil
	}
	if receipt == &u.NXBegin {
		// Allow a new clear for this run, even if its final request is
		// byte-identical to the previous run. A failed start rolls back.
		u.NXFinish, u.NXWave = store.NXReceipt{}, store.NXReceipt{}
	}
	if receipt == &u.NXWave && !u.Battle.IsActive {
		return nil, status.Error(codes.FailedPrecondition, "wave already closed")
	}
	if receipt == &u.NXPack && u.NXPurchasePending != "" && receipt.Path != "" {
		return nil, status.Error(codes.FailedPrecondition, "confirm the pending local pack first")
	}
	out, err := e.chain(ctx, req, info, handler)
	if err != nil {
		return nil, err
	}
	data, err := proto.MarshalOptions{Deterministic: true}.Marshal(out.(proto.Message))
	if err != nil {
		return nil, err
	}
	next := store.NXReceipt{Path: path, Digest: digest, ResponseType: string(out.(proto.Message).ProtoReflect().Descriptor().FullName())}
	// Bound total receipt storage well below the 16 MiB profile ceiling.
	if len(data) > 128<<10 {
		next.Omitted = true
	} else {
		next.Payload = string(data)
	}
	if tr, ok := grpc.ServerTransportStreamFromContext(ctx).(*trailers); ok {
		next.Names = strings.Join(tr.md.Get("x-apb-update-user-data-names"), ",")
	}
	*receipt = next
	e.db.dirty = true
	return out, nil
}
