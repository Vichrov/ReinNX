package service

import (
	"context"
	"fmt"
	"log"
	"math"
	"time"

	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/gameutil"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/types/known/emptypb"
)

type ShopServiceServer struct {
	pb.UnimplementedShopServiceServer
	users    store.UserRepository
	sessions store.SessionRepository
	holder   *runtime.Holder
}

func NewShopServiceServer(users store.UserRepository, sessions store.SessionRepository, holder *runtime.Holder) *ShopServiceServer {
	return &ShopServiceServer{users: users, sessions: sessions, holder: holder}
}

func (s *ShopServiceServer) Buy(ctx context.Context, req *pb.BuyRequest) (*pb.BuyResponse, error) {
	log.Printf("[ShopService] Buy: shopId=%d items=%v", req.ShopId, req.ShopItems)

	cat := s.holder.Get()
	catalog := cat.Shop
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()

	// Check every item before spending anything. Only an enabled Global
	// campaign uses this guard, even when another region reuses the IDs.
	for item := range req.ShopItems {
		if id, ok := catalog.ClosedRecordItems[item]; ok {
			if e := findCatalogEntry(cat.GachaEntries, id); e != nil && e.JapaneseCampaign && gachaActiveAt(*e, nowMillis) {
				return nil, status.Error(codes.FailedPrecondition, "record exchange is closed")
			}
		}
	}

	granter := cat.QuestHandler.Granter
	var overflow []store.GrantOverflow
	rejection := model.NetworkMessageCode(0)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		resetShopStock(catalog, user, nowMillis)

		// Check the whole basket before spending anything: an unknown item, a
		// quantity under one or one that overflows, a sold-out stock or a
		// total the player cannot pay refuses the purchase.
		prices := map[[2]int32]int64{}
		for shopItemId, qty := range req.ShopItems {
			item, ok := catalog.Items[shopItemId]
			if !ok || !isValidShopQuantity(cat, user, shopItemId, qty) {
				log.Printf("[ShopService] Buy: refused shopItemId=%d qty=%d", shopItemId, qty)
				rejection = model.NetworkMessageCodeProcessFailed
				return
			}
			if exceedsShopStock(catalog, user, shopItemId, qty) {
				log.Printf("[ShopService] Buy: shopItemId=%d is sold out", shopItemId)
				rejection = model.NetworkMessageCodeProcessFailed
				return
			}

			totalPrice, _ := gameutil.MulInt32(item.Price, qty)
			prices[[2]int32{item.PriceType, item.PriceId}] += int64(totalPrice)
		}
		for key, amount := range prices {
			if amount > math.MaxInt32 || !store.HasPrice(user, key[0], key[1], int32(amount)) {
				rejection = shopPriceRejection(key[0])
				return
			}
		}

		for shopItemId, qty := range req.ShopItems {
			item := catalog.Items[shopItemId]

			totalPrice := item.Price * qty
			if err := store.DeductPrice(user, item.PriceType, item.PriceId, totalPrice); err != nil {
				log.Printf("[ShopService] Buy: deduct failed shopItemId=%d: %v", shopItemId, err)
                // Different price types can draw on the same wallet. Let the
                // request boundary roll back the entire basket, including stock.
                rejection = shopPriceRejection(item.PriceType)
                return
			}

			giftText := shopOverflowGiftText(item.PriceType)
			for _, content := range catalog.Contents[shopItemId] {
				overflow = append(overflow, granter.GrantFullAs(user,
					model.PossessionType(content.PossessionType),
					content.PossessionId,
					content.Count*qty,
					nowMillis,
					giftText,
				)...)
			}

			applyShopContentEffects(cat, user, shopItemId, qty, nowMillis)
			grantShopMissions(cat, user, shopItemId, nowMillis)

			si := user.ShopItems[shopItemId]
			si.ShopItemId = shopItemId
			if !modUnlimitedStock(catalog, item) {
				si.BoughtCount += qty
			}
			si.LatestBoughtCountChangedDatetime = nowMillis
			si.LatestVersion = nowMillis
			user.ShopItems[shopItemId] = si

			countShopPurchase(catalog, user, shopItemId, nowMillis)
		}
		store.TakeGrantOverflow(user)
	})
	if err != nil {
		return nil, fmt.Errorf("shop buy: %w", err)
	}
	if rejection != 0 {
		return nil, APBError(ctx, model.ScreenTransitionTypeStay, rejection)
	}

	return &pb.BuyResponse{
		OverflowPossession: overflowPossessions(overflow),
	}, nil
}

// shopOverflowGiftText is the MGiftText for shop items over a possession
// limit: 31 for the premium (gem / real money) shop, 32 for exchanges.
func shopOverflowGiftText(priceType int32) int32 {
	switch priceType {
	case model.PriceTypeGem, model.PriceTypePaidGem, model.PriceTypePlatformPayment:
		return store.GiftTextPremiumShopOverflow
	}
	return store.GiftTextExchangeShopOverflow
}

func overflowPossessions(overflow []store.GrantOverflow) []*pb.Possession {
	out := make([]*pb.Possession, 0, len(overflow))
	for _, o := range overflow {
		out = append(out, &pb.Possession{
			PossessionType: int32(o.PossessionType),
			PossessionId:   o.PossessionId,
			Count:          o.Count,
		})
	}
	return out
}

// resetShopStock refills limited stock whose reset period has passed. The
// client shows MaxCount - BoughtCount with no date check, so the server zeroes
// BoughtCount once the GMT-8 day, week (period 7) or month a purchase was
// made in has ended.
func resetShopStock(catalog *masterdata.ShopCatalog, user *store.UserState, nowMillis int64) {
	syncLineupUpdateCount(user, nowMillis)
	for id, si := range user.ShopItems {
		if si.BoughtCount == 0 {
			continue
		}
		// A mod lifted this item's limit: it shows in stock again, also when
		// it sold out before the mod was turned on.
		if modUnlimitedStock(catalog, catalog.Items[id]) {
			si.BoughtCount = 0
			si.LatestBoughtCountChangedDatetime = nowMillis
			si.LatestVersion = nowMillis
			user.ShopItems[id] = si
			continue
		}
		reset, ok := catalog.LimitedStockReset[catalog.Items[id].ShopItemLimitedStockId]
		if !ok {
			continue
		}
		start, ok := shopStockPeriodStart(reset, nowMillis)
		if !ok || si.LatestBoughtCountChangedDatetime >= start {
			continue
		}
		si.BoughtCount = 0
		si.LatestBoughtCountChangedDatetime = nowMillis
		si.LatestVersion = nowMillis
		user.ShopItems[id] = si
	}
}

// shopStockPeriodStart is the start of the reset period containing nowMillis.
func shopStockPeriodStart(reset masterdata.ShopStockReset, nowMillis int64) (int64, bool) {
	period := max(reset.Period, 1)
	switch reset.Type {
	case masterdata.ShopAutoResetDaily:
		switch period {
		case 1:
			return gametime.StartOfDay(nowMillis), true
		case 7:
			return gametime.WeeklyVersion(nowMillis), true
		}
		const dayMillis = 24 * 60 * 60 * 1000
		// Periods of several days count whole days: Start a new day resets
		// dailies only.
		day := gametime.BaseStartOfDay(nowMillis)
		days := (day - gametime.BaseStartOfDay(0)) / dayMillis
		return day - (days%int64(period))*dayMillis, true
	case masterdata.ShopAutoResetMonthly:
		t := time.UnixMilli(nowMillis).In(gametime.Zone)
		months := (t.Year()*12 + int(t.Month()) - 1) / int(period) * int(period)
		return time.Date(months/12, time.Month(months%12+1), 1, 0, 0, 0, 0, gametime.Zone).UnixMilli(), true
	}
	return 0, false
}

func (s *ShopServiceServer) RefreshUserData(ctx context.Context, req *pb.RefreshRequest) (*pb.RefreshResponse, error) {
	log.Printf("[ShopService] RefreshUserData: isGemUsed=%v", req.IsGemUsed)

	catalog := s.holder.Get().Shop
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()

	lackGem := false
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		resetShopStock(catalog, user, nowMillis)
		if len(user.ShopReplaceableLineup) == 0 && len(catalog.ItemShopPool) > 0 {
			for i, itemId := range catalog.ItemShopPool {
				slot := int32(i + 1)
				user.ShopReplaceableLineup[slot] = store.UserShopReplaceableLineupState{
					SlotNumber:    slot,
					ShopItemId:    itemId,
					LatestVersion: nowMillis,
				}
			}
		}
		if req.IsGemUsed {
			price := replaceableRefreshGems(user.ShopReplaceable.LineupUpdateCount)
			if err := store.DeductPrice(user, model.PriceTypeGem, 0, price); err != nil {
				log.Printf("[ShopService] RefreshUserData: %v", err)
				lackGem = true
				return
			}
			log.Printf("[ShopService] RefreshUserData: refresh %d for %d gems", user.ShopReplaceable.LineupUpdateCount, price)
			user.ShopReplaceable.LineupUpdateCount++
			user.ShopReplaceable.LatestVersion = nowMillis
			user.ShopReplaceable.LatestLineupUpdateDatetime = nowMillis
			for _, itemId := range catalog.ItemShopPool {
				if si, ok := user.ShopItems[itemId]; ok {
					si.BoughtCount = 0
					si.LatestVersion = nowMillis
					user.ShopItems[itemId] = si
				}
			}
		}
	})
	if err != nil {
		return nil, fmt.Errorf("shop refresh: %w", err)
	}
	if lackGem {
		return nil, APBError(ctx, model.ScreenTransitionTypeStay, model.NetworkMessageCodeNotEnoughGem)
	}

	return &pb.RefreshResponse{}, nil
}

func (s *ShopServiceServer) GetCesaLimit(_ context.Context, _ *emptypb.Empty) (*pb.GetCesaLimitResponse, error) {
	log.Printf("[ShopService] GetCesaLimit")
	return &pb.GetCesaLimitResponse{
		CesaLimit: []*pb.CesaLimit{},
	}, nil
}

func (s *ShopServiceServer) CreatePurchaseTransaction(ctx context.Context, req *pb.CreatePurchaseTransactionRequest) (*pb.CreatePurchaseTransactionResponse, error) {
	log.Printf("[ShopService] CreatePurchaseTransaction: shopId=%d shopItemId=%d productId=%s",
		req.ShopId, req.ShopItemId, req.ProductId)

	cat := s.holder.Get()
	catalog := cat.Shop
	userId := CurrentUserId(ctx, s.users, s.sessions)
	nowMillis := gametime.NowMillis()

	granter := cat.QuestHandler.Granter
	var refused error
	rejection := model.NetworkMessageCode(0)
	_, err := s.users.UpdateUser(userId, func(user *store.UserState) {
		resetShopStock(catalog, user, nowMillis)
		item, ok := catalog.Items[req.ShopItemId]
		if !ok {
			log.Printf("[ShopService] CreatePurchaseTransaction: unknown shopItemId=%d", req.ShopItemId)
			return
		}
		limited := isLimitedOffer(req.ShopItemId)
		if refused = checkLimitedOffer(catalog, user, item, limited, nowMillis); refused != nil {
			return
		}
		// A pack whose stock is bought up stays sold out until its period
		// resets, instead of starting over.
		if exceedsShopStock(catalog, user, req.ShopItemId, 1) {
			log.Printf("[ShopService] CreatePurchaseTransaction: shopItemId=%d is sold out", req.ShopItemId)
			rejection = model.NetworkMessageCodeProcessFailed
			return
		}

		if err := store.DeductPrice(user, item.PriceType, item.PriceId, item.Price); err != nil {
			log.Printf("[ShopService] CreatePurchaseTransaction: deduct failed: %v", err)
			rejection = shopPriceRejection(item.PriceType)
			return
		}

		for _, content := range catalog.Contents[req.ShopItemId] {
			granter.GrantFullAs(user,
				model.PossessionType(content.PossessionType),
				content.PossessionId,
				content.Count,
				nowMillis,
				store.GiftTextPremiumShopOverflow,
			)
		}
		store.TakeGrantOverflow(user)

		applyShopContentEffects(cat, user, req.ShopItemId, 1, nowMillis)
		grantShopMissions(cat, user, req.ShopItemId, nowMillis)

		si := user.ShopItems[req.ShopItemId]
		si.ShopItemId = req.ShopItemId
		if !modUnlimitedStock(catalog, item) {
			si.BoughtCount++
		}
		si.LatestBoughtCountChangedDatetime = nowMillis
		si.LatestVersion = nowMillis
		user.ShopItems[req.ShopItemId] = si

		countShopPurchase(catalog, user, req.ShopItemId, nowMillis)
	})
	if err != nil {
		return nil, fmt.Errorf("create purchase transaction: %w", err)
	}
	if refused != nil {
		log.Printf("[ShopService] CreatePurchaseTransaction refused: %v", refused)
		return nil, status.Error(codes.FailedPrecondition, refused.Error())
	}
	if rejection != 0 {
		return nil, APBError(ctx, model.ScreenTransitionTypeStay, rejection)
	}

	txId := fmt.Sprintf("tx_%d_%d_%d", userId, req.ShopItemId, nowMillis)

	return &pb.CreatePurchaseTransactionResponse{
		PurchaseTransactionId: txId,
	}, nil
}

func (s *ShopServiceServer) PurchaseGooglePlayStoreProduct(ctx context.Context, req *pb.PurchaseGooglePlayStoreProductRequest) (*pb.PurchaseGooglePlayStoreProductResponse, error) {
	log.Printf("[ShopService] PurchaseGooglePlayStoreProduct: txId=%s", req.PurchaseTransactionId)

	userId := CurrentUserId(ctx, s.users, s.sessions)
	_, err := s.users.LoadUser(userId)
	if err != nil {
		return nil, fmt.Errorf("purchase google play: %w", err)
	}

	return &pb.PurchaseGooglePlayStoreProductResponse{
		OverflowPossession: []*pb.Possession{},
	}, nil
}

func countShopPurchase(catalog *masterdata.ShopCatalog, user *store.UserState, shopItemId int32, nowMillis int64) {
	switch catalog.GroupTypeByItem[shopItemId] {
	case model.ShopGroupTypeItemShop:
		store.AddPlayHistory(user, model.PlayHistoryTypeItemShopPurchases, 1, nowMillis)
	case model.ShopGroupTypeExchangeShop:
		store.AddPlayHistory(user, model.PlayHistoryTypeExchangeTrades, 1, nowMillis)
	}
}

func applyShopContentEffects(cat *runtime.Catalogs, user *store.UserState, shopItemId, qty int32, nowMillis int64) {
	for _, effect := range cat.Shop.Effects[shopItemId] {
		if !applyRecoveryEffect(cat, user, effect.EffectTargetType, effect.EffectValueType, effect.EffectValue, qty, nowMillis) {
			log.Printf("[ShopService] unhandled effect: shopItemId=%d targetType=%d", shopItemId, effect.EffectTargetType)
		}
	}
}

func grantShopMissions(cat *runtime.Catalogs, user *store.UserState, shopItemId int32, nowMillis int64) {
	for _, pack := range cat.Shop.MissionPacks[shopItemId] {
		cat.Mission.Grant(user, pack.MissionGroupId, time.UnixMilli(nowMillis))
	}
}

// The client reads BoughtCount as stored, so the reset has to be written here.
func restockShopItems(catalog *masterdata.ShopCatalog, user *store.UserState, nowMillis int64) {
	for shopItemId, si := range user.ShopItems {
		stock, ok := catalog.LimitedStock[catalog.Items[shopItemId].ShopItemLimitedStockId]
		if !ok || !stock.Expired(si.BoughtCount, si.LatestBoughtCountChangedDatetime, nowMillis) {
			continue
		}

		si.BoughtCount = 0
		si.LatestBoughtCountChangedDatetime = nowMillis
		si.LatestVersion = nowMillis
		user.ShopItems[shopItemId] = si
	}
}

func exceedsShopStock(catalog *masterdata.ShopCatalog, user *store.UserState, shopItemId, qty int32) bool {
	stock, ok := catalog.LimitedStock[catalog.Items[shopItemId].ShopItemLimitedStockId]
	// The Unlimited shop stock mod lifts the limit of restocking items.
	if !ok || !stock.IsEnforced() || modUnlimitedStock(catalog, catalog.Items[shopItemId]) {
		return false
	}

	return int64(user.ShopItems[shopItemId].BoughtCount)+int64(qty) > int64(stock.MaxCount)
}

func isValidShopQuantity(cat *runtime.Catalogs, user *store.UserState, shopItemId, qty int32) bool {
	if qty < 1 || int64(user.ShopItems[shopItemId].BoughtCount)+int64(qty) > math.MaxInt32 {
		return false
	}

	if _, fits := gameutil.MulInt32(cat.Shop.Items[shopItemId].Price, qty); !fits {
		return false
	}

	for _, content := range cat.Shop.Contents[shopItemId] {
		if _, fits := gameutil.MulInt32(content.Count, qty); !fits {
			return false
		}
	}

	return true
}

func shopPriceRejection(priceType int32) model.NetworkMessageCode {
	if priceType == model.PriceTypeGem || priceType == model.PriceTypePaidGem {
		return model.NetworkMessageCodeNotEnoughGem
	}

	return model.NetworkMessageCodeProcessFailed
}

func isCountedEquipment(possessionType model.PossessionType) bool {
	switch possessionType {
	case model.PossessionTypeWeapon, model.PossessionTypeWeaponEnhanced, model.PossessionTypeParts, model.PossessionTypePartsEnhanced:
		return true
	}

	return false
}
