package service

import (
	"context"
	"log"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/store"

	emptypb "google.golang.org/protobuf/types/known/emptypb"
)

type NotificationServiceServer struct {
	pb.UnimplementedNotificationServiceServer
	users    store.UserRepository
	sessions store.SessionRepository
}

func NewNotificationServiceServer(users store.UserRepository, sessions store.SessionRepository) *NotificationServiceServer {
	return &NotificationServiceServer{users: users, sessions: sessions}
}

func (s *NotificationServiceServer) GetHeaderNotification(ctx context.Context, req *emptypb.Empty) (*pb.GetHeaderNotificationResponse, error) {
	log.Printf("[NotificationService] GetHeaderNotification")
	userId := CurrentUserId(ctx, s.users, s.sessions)
	header, err := s.headerNotification(userId)
	if err != nil {
		return &pb.GetHeaderNotificationResponse{}, nil
	}
	return &pb.GetHeaderNotificationResponse{
		GiftNotReceiveCount:       header.GiftNotReceiveCount,
		FriendRequestReceiveCount: header.FriendRequestReceiveCount,
		IsExistUnreadInformation:  header.IsExistUnreadInformation,
	}, nil
}

func (s *NotificationServiceServer) headerNotification(userID int64) (store.NotificationState, error) {
	if reader, ok := s.users.(interface {
		LoadHeaderNotification(int64, int64) (store.NotificationState, error)
	}); ok {
		return reader.LoadHeaderNotification(userID, gametime.NowMillis())
	}
	user, err := s.users.LoadUser(userID)
	if err != nil {
		return store.NotificationState{}, err
	}
	header := user.Notifications
	header.GiftNotReceiveCount = liveGiftCount(user.Gifts.NotReceived, gametime.NowMillis())
	return header, nil
}
