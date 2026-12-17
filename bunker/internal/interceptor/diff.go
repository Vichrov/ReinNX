package interceptor

import (
	"context"
	"log"
	"reflect"
	"sort"
	"strings"
	"sync"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/service"
	"lunar-tear/server/internal/store"
	"lunar-tear/server/internal/userdata"

	"google.golang.org/grpc"
	"google.golang.org/grpc/metadata"
)

type diffUserDataGetter interface {
	GetDiffUserData() map[string]*pb.DiffData
}

var (
	diffFieldCache sync.Map // map[reflect.Type]bool
	diffDataMapTyp = reflect.TypeFor[map[string]*pb.DiffData]()
)

func hasDiffField(resp any) bool {
	t := reflect.TypeOf(resp)
	if cached, ok := diffFieldCache.Load(t); ok {
		return cached.(bool)
	}
	elem := t
	if elem.Kind() == reflect.Pointer {
		elem = elem.Elem()
	}
	f, ok := elem.FieldByName("DiffUserData")
	result := ok && f.Type == diffDataMapTyp
	diffFieldCache.Store(t, result)
	return result
}

func NewDiffInterceptor(
	users store.UserRepository,
	sessions store.SessionRepository,
) grpc.UnaryServerInterceptor {
	return func(
		ctx context.Context,
		req any,
		info *grpc.UnaryServerInfo,
		handler grpc.UnaryHandler,
	) (any, error) {
		if skipDiffForMethod(info.FullMethod) {
			return handler(ctx, req)
		}
		// These handlers or the mission transaction supply the response diff.
		if handlerDiffsItself(info.FullMethod) || missionDiffOnly(info.FullMethod) {
			resp, err := handler(ctx, req)
			if getter, ok := resp.(diffUserDataGetter); ok && err == nil {
				setUpdateNamesTrailer(ctx, getter.GetDiffUserData())
			}
			return resp, err
		}

		userId := service.CurrentUserId(ctx, users, sessions)
		if userId == 0 {
			return handler(ctx, req)
		}

		before, err := users.LoadUser(userId)
		if err != nil {
			return handler(ctx, req)
		}

		resp, handlerErr := handler(ctx, req)
		if handlerErr != nil || resp == nil {
			return resp, handlerErr
		}

		if !hasDiffField(resp) {
			return resp, nil
		}

		if getter, ok := resp.(diffUserDataGetter); ok {
			if existing := getter.GetDiffUserData(); len(existing) > 0 {
				setUpdateNamesTrailer(ctx, existing)
				return resp, nil
			}
		}

		after, err := users.LoadUser(userId)
		if err != nil {
			return resp, nil
		}

		setUpdateNamesTrailer(ctx, setResponseDiff(resp, &before, &after))
		return resp, nil
	}
}

func setResponseDiff(resp any, before, after *store.UserState) map[string]*pb.DiffData {
	changed := userdata.ChangedTables(before, after)
	if len(changed) == 0 {
		return nil
	}
	delta := userdata.ComputeDelta(before, after, changed)
	reflect.ValueOf(resp).Elem().FieldByName("DiffUserData").Set(reflect.ValueOf(delta))
	return delta
}

// These handlers only read the save. Their mission transaction captures all
// changes for the response, including daily resets and limited offers.
func missionDiffOnly(method string) bool {
	switch method {
	case pb.NotificationService_GetHeaderNotification_FullMethodName,
		pb.FriendService_GetUser_FullMethodName,
		pb.FriendService_GetFriendList_FullMethodName,
		pb.FriendService_GetFriendRequestList_FullMethodName,
		pb.FriendService_SearchRecommendedUsers_FullMethodName:
		return true
	}
	return false
}

// These handlers produce their own complete save diff. Memoir sale settings
// track missions in the same transaction. Updating a gimmick sequence only
// adds that sequence and has no mission changes.
func handlerDiffsItself(method string) bool {
	switch method {
	case pb.GimmickService_UpdateSequence_FullMethodName, pb.QuestService_SetAutoSaleSetting_FullMethodName:
		return true
	}
	return false
}

func skipDiffForMethod(method string) bool {
	switch method {
	case "/apb.api.user.UserService/Auth",
		"/apb.api.user.UserService/RegisterUser",
		"/apb.api.user.UserService/TransferUser",
		"/apb.api.user.UserService/TransferUserByFacebook",
		"/apb.api.config.ConfigService/GetConfig",
		"/apb.api.data.DataService/GetLatestMasterDataVersion",
		"/apb.api.data.DataService/GetUserDataNameV2",
		"/apb.api.data.DataService/GetUserData":
		return true
	}
	return false
}

func setUpdateNamesTrailer(ctx context.Context, diff map[string]*pb.DiffData) {
	if len(diff) == 0 {
		return
	}
	keys := make([]string, 0, len(diff))
	for key := range diff {
		keys = append(keys, key)
	}
	sort.Strings(keys)
	value := strings.Join(keys, ",")
	if err := grpc.SetTrailer(ctx, metadata.Pairs("x-apb-update-user-data-names", value)); err != nil {
		log.Printf("[DiffInterceptor] failed to set trailer: %v", err)
	}
}
