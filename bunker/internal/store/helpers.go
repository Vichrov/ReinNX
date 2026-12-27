package store

import (
	"errors"
	"fmt"
	"log"
	"slices"
	"sort"

	"github.com/google/uuid"

	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/gameutil"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/partslottery"
	"lunar-tear/server/internal/playhistory"
)

const PlaceholderDeckPower int32 = 100

// ErrNotEnoughGem marks a price the user's gems cannot cover, so a service can
// answer with the game's own "not enough gems" message.
var ErrNotEnoughGem = errors.New("not enough gems")

// HasPrice reports whether the user can pay a price. A negative amount never
// can, and a price type the server does not know only passes when it is free.
func HasPrice(user *UserState, priceType, priceId, amount int32) bool {
	if amount < 0 {
		return false
	}

	switch priceType {
	case model.PriceTypeConsumableItem:
		return user.ConsumableItems[priceId] >= amount
	case model.PriceTypeGem:
		return int64(user.Gem.FreeGem)+int64(user.Gem.PaidGem) >= int64(amount)
	case model.PriceTypePaidGem:
		return user.Gem.PaidGem >= amount
	case model.PriceTypePlatformPayment:
		return true
	}

	return amount == 0
}

func DeductPrice(user *UserState, priceType, priceId, amount int32) error {
	if !HasPrice(user, priceType, priceId, amount) {
		if priceType == model.PriceTypeGem || priceType == model.PriceTypePaidGem {
			return fmt.Errorf("%w: need %d", ErrNotEnoughGem, amount)
		}

		return fmt.Errorf("insufficient price type=%d id=%d need %d", priceType, priceId, amount)
	}

	switch priceType {
	case model.PriceTypeConsumableItem:
		user.ConsumableItems[priceId] -= amount
	case model.PriceTypeGem:
		if user.Gem.FreeGem >= amount {
			user.Gem.FreeGem -= amount
		} else {
			amount -= user.Gem.FreeGem
			user.Gem.FreeGem = 0
			user.Gem.PaidGem -= amount
		}
	case model.PriceTypePaidGem:
		user.Gem.PaidGem -= amount
	case model.PriceTypePlatformPayment:
		// real-money purchase -- treat as free on private server
	}

	return nil
}

func AddPlayHistory(user *UserState, historyType model.PlayHistoryType, count, nowMillis int64) {
	user.PlayHistory[historyType] += count
	RecordPlayActivity(user, historyType, nowMillis)
}

func RecordPlayActivity(user *UserState, historyType model.PlayHistoryType, nowMillis int64) {
	category, ok := playhistory.CategoryOf(historyType)
	if !ok {
		return
	}

	windowStart := playhistory.WindowStart(nowMillis)
	for key := range user.PlayActivity {
		if key.Day < windowStart {
			delete(user.PlayActivity, key)
		}
	}

	user.PlayActivity[playhistory.ActivityKey{Category: category, Day: gametime.StartOfDayMillisAt(nowMillis)}]++
}

func HasPossession(user *UserState, possessionType model.PossessionType, possessionId, count int32) bool {
	if count < 0 {
		return false
	}

	switch possessionType {
	case model.PossessionTypeMaterial:
		return user.Materials[possessionId] >= count
	case model.PossessionTypeConsumableItem:
		return user.ConsumableItems[possessionId] >= count
	case model.PossessionTypePaidGem:
		return user.Gem.PaidGem >= count
	case model.PossessionTypeFreeGem:
		return user.Gem.FreeGem >= count
	case model.PossessionTypeImportantItem:
		return user.ImportantItems[possessionId] >= count
	case model.PossessionTypeCostume:
		return ownedCount(user.Costumes, func(row CostumeState) bool { return row.CostumeId == possessionId }) >= count
	case model.PossessionTypeWeapon:
		return ownedCount(user.Weapons, func(row WeaponState) bool { return row.WeaponId == possessionId }) >= count
	case model.PossessionTypeCompanion:
		return ownedCount(user.Companions, func(row CompanionState) bool { return row.CompanionId == possessionId }) >= count
	}

	return false
}

func ownedCount[V any](rows map[string]V, matches func(V) bool) int32 {
	var owned int32
	for _, row := range rows {
		if matches(row) {
			owned++
		}
	}

	return owned
}

func DeductPossession(user *UserState, possessionType model.PossessionType, possessionId, count int32) error {
	if !HasPossession(user, possessionType, possessionId, count) {
		return fmt.Errorf("insufficient possession type=%d id=%d need %d", possessionType, possessionId, count)
	}

	switch possessionType {
	case model.PossessionTypeMaterial:
		user.Materials[possessionId] -= count
		if user.Materials[possessionId] <= 0 {
			delete(user.Materials, possessionId)
		}
	case model.PossessionTypeConsumableItem:
		user.ConsumableItems[possessionId] -= count
		if user.ConsumableItems[possessionId] <= 0 {
			delete(user.ConsumableItems, possessionId)
		}
	case model.PossessionTypePaidGem:
		user.Gem.PaidGem -= count
	case model.PossessionTypeFreeGem:
		user.Gem.FreeGem -= count
	}

	return nil
}

func GrantPossession(user *UserState, possessionType model.PossessionType, possessionId, count int32) {
	switch possessionType {
	case model.PossessionTypeMaterial:
		user.Materials[possessionId] += count
		combinePieces(user, possessionId) // Bunker: ten pieces make the whole item (bunker_pieces.go)
	case model.PossessionTypeConsumableItem:
		user.ConsumableItems[TicketStack(possessionId)] += count // Bunker: one stack per element ticket (bunker_tickets.go)
	case model.PossessionTypePaidGem:
		user.Gem.PaidGem += count
	case model.PossessionTypeFreeGem:
		user.Gem.FreeGem += count
	case model.PossessionTypeImportantItem:
		user.ImportantItems[possessionId] += count
	case model.PossessionTypePremiumItem:
		user.PremiumItems[possessionId] = gametime.NowMillis()
	case model.PossessionTypeThought:
		GrantThought(user, possessionId, gametime.NowMillis())
	default:
		log.Printf("[GrantPossession] unhandled type=%d id=%d count=%d", possessionType, possessionId, count)
	}
}

type CostumeRef struct {
	CharacterId int32
	RarityType  int32
}

type CostumeEnhancedRef struct {
	CostumeId        int32
	LimitBreakCount  int32
	Level            int32
	ActiveSkillLevel int32
	AwakenCount      int32
}

type CompanionEnhancedRef struct {
	CompanionId int32
	Level       int32
}

type WeaponRef struct {
	WeaponSkillGroupId                 int32
	WeaponAbilityGroupId               int32
	WeaponStoryReleaseConditionGroupId int32
}

type WeaponStoryReleaseCond struct {
	StoryIndex                      int32
	WeaponStoryReleaseConditionType model.WeaponStoryReleaseConditionType
	ConditionValue                  int32
}

type PartsRef struct {
	PartsGroupId                  int32
	RarityType                    int32
	PartsInitialLotteryId         int32
	PartsStatusMainLotteryGroupId int32
	PartsStatusSubLotteryGroupId  int32
}

// DuplicateExchange is one possession given in place of a costume or
// companion the player already owns (m_costume_duplication_exchange_possession_group,
// m_companion_duplication_exchange_possession_group).
type DuplicateExchange struct {
	PossessionType model.PossessionType
	PossessionId   int32
	Count          int32
}

// PossessionLimits are MConfig POSSESSION_COUNT_LIMIT_*: the most a player
// can hold. Zero means no limit.
type PossessionLimits struct {
	Weapon         int32 // weapons owned
	Parts          int32 // parts owned
	Material       int32 // per material
	ConsumableItem int32 // per consumable item, except gold
	Money          int32 // gold
	ImportantItem  int32 // per important item
	GachaMedal     int32 // per gacha medal (ConsumableItemType GACHA_MEDAL)
}

// MGiftText ids of the gifts the server sends.
const (
	GiftTextSummons              int32 = 1  // "Earned from summons."
	GiftTextDuplicateCostume     int32 = 6  // "Earned from obtaining a duplicate costume."
	GiftTextDuplicateCompanion   int32 = 7  // "Earned from obtaining a duplicate companion."
	GiftTextOverflow             int32 = 11 // "A gift for holding too many items."
	GiftTextPremiumShopOverflow  int32 = 31 // "Item that exceeded the cap due to a purchase at the premium shop."
	GiftTextExchangeShopOverflow int32 = 32 // "Item that exceeded the cap due to an exchange at the shop."
)

// GiftExpirationMillis is how long a gift the server sends stays claimable.
const GiftExpirationMillis int64 = 30 * 24 * 60 * 60 * 1000

// GrantOverflow is what a grant sent to the gift box because of a limit.
type GrantOverflow struct {
	PossessionType model.PossessionType
	PossessionId   int32
	Count          int32
}

type PossessionGranter struct {
	CostumeById           map[int32]CostumeRef
	CostumeEnhancedById   map[int32]CostumeEnhancedRef
	CompanionEnhancedById map[int32]CompanionEnhancedRef
	CostumeExpByRarity    map[int32][]int32
	ApplyCostumeAwaken    func(user *UserState, costumeUuid string, costumeId, step int32, nowMillis int64)

	WeaponById         map[int32]WeaponRef
	WeaponSkillSlots   map[int32][]int32
	WeaponAbilitySlots map[int32][]int32
	ReleaseConditions  map[int32][]WeaponStoryReleaseCond

	PartsById map[int32]PartsRef

	PartsSellPriceL1ByRarity map[int32]int32
	GoldConsumableItemId     int32

	// Bunker: duplicates become their exchange possessions, and grants past a
	// possession limit go to the gift box.
	CostumeDuplicateExchange   map[int32][]DuplicateExchange // CostumeId ->
	CompanionDuplicateExchange map[int32][]DuplicateExchange // CompanionId ->
	// CostumeExpForLevel is the exp a costume has on reaching level; used for
	// enhanced costumes when CostumeExpByRarity has no row.
	CostumeExpForLevel func(costumeId, level int32) int32

	Limits PossessionLimits
	// GachaMedalItemIds are the consumable items of ConsumableItemType
	// GACHA_MEDAL, limited by Limits.GachaMedal instead of ConsumableItem.
	GachaMedalItemIds map[int32]bool
	// Rewrite, when set, changes what is granted before it is (Pod Programs >
	// Mods: an item that arrives as another).
	Rewrite func(possessionType model.PossessionType, possessionId, count int32) (model.PossessionType, int32, int32)

	LastChangedStoryWeaponIds []int32
}

func (g *PossessionGranter) DrainChangedStoryWeaponIds() []int32 {
	ids := g.LastChangedStoryWeaponIds
	g.LastChangedStoryWeaponIds = nil
	return ids
}

func CanGrant(possessionType model.PossessionType) bool {
	switch possessionType {
	case model.PossessionTypeCostume, model.PossessionTypeCostumeEnhanced,
		model.PossessionTypeWeapon, model.PossessionTypeWeaponEnhanced,
		model.PossessionTypeCompanion, model.PossessionTypeCompanionEnhanced,
		model.PossessionTypeParts, model.PossessionTypePartsEnhanced,
		model.PossessionTypeMaterial, model.PossessionTypeConsumableItem,
		model.PossessionTypePaidGem, model.PossessionTypeFreeGem,
		model.PossessionTypeImportantItem, model.PossessionTypePremiumItem,
		model.PossessionTypeThought:
		return true
	}

	return false
}

func GrantThought(user *UserState, thoughtId int32, nowMillis int64) bool {
	for _, t := range user.Thoughts {
		if t.ThoughtId == thoughtId {
			return false
		}
	}
	if user.Thoughts == nil {
		user.Thoughts = make(map[string]ThoughtState)
	}

	key := uuid.New().String()
	user.Thoughts[key] = ThoughtState{
		UserThoughtUuid:     key,
		ThoughtId:           thoughtId,
		AcquisitionDatetime: nowMillis,
		LatestVersion:       nowMillis,
	}

	return true
}

// GrantFull grants count of a possession the way every reward path does and
// reports whether anything was granted: false for a possession type the
// server cannot grant, or a debris the player already has. Bunker: a costume
// or companion the player already owns becomes its duplicate exchange
// possessions instead, and what would go past a possession limit goes to the
// gift box as "A gift for holding too many items" (see GrantFullAs).
func (g *PossessionGranter) GrantFull(user *UserState, possessionType model.PossessionType, possessionId, count int32, nowMillis int64) bool {
	if !CanGrant(possessionType) {
		log.Printf("[GrantFull] unhandled type=%d id=%d count=%d", possessionType, possessionId, count)
		return false
	}
	if possessionType == model.PossessionTypeThought {
		return GrantThought(user, possessionId, nowMillis)
	}

	g.GrantFullAs(user, possessionType, possessionId, count, nowMillis, GiftTextOverflow)

	return true
}

// GrantFullAs is GrantFull with the MGiftText id for anything that would go
// past a possession limit: that part is sent to the gift box instead of being
// dropped or refused. It returns what went to the gift box; the same entries
// are also added to user.Ext.GrantOverflow for TakeGrantOverflow.
func (g *PossessionGranter) GrantFullAs(user *UserState, possessionType model.PossessionType, possessionId, count int32, nowMillis int64, giftTextId int32) []GrantOverflow {
	start := len(user.Ext.GrantOverflow)
	n := max(count, 1)
	switch possessionType {
	case model.PossessionTypeCostume:
		for range n {
			if g.GrantCostume(user, possessionId, nowMillis) == "" {
				g.grantExchange(user, g.CostumeDuplicateExchange[possessionId], nowMillis, GiftTextDuplicateCostume)
			}
		}
	case model.PossessionTypeCostumeEnhanced:
		for range n {
			if !g.GrantCostumeEnhanced(user, possessionId, nowMillis) {
				costumeId := possessionId
				if ref, ok := g.CostumeEnhancedById[possessionId]; ok {
					costumeId = ref.CostumeId
				}
				g.grantExchange(user, g.CostumeDuplicateExchange[costumeId], nowMillis, GiftTextDuplicateCostume)
			}
		}
	case model.PossessionTypeWeapon, model.PossessionTypeWeaponEnhanced:
		over := int32(0)
		for range n {
			if g.Limits.Weapon > 0 && len(user.Weapons) >= int(g.Limits.Weapon) {
				over++
				continue
			}
			g.GrantWeapon(user, possessionId, nowMillis)
		}
		g.sendOverflow(user, possessionType, possessionId, over, nowMillis, giftTextId)
	case model.PossessionTypeCompanion:
		for range n {
			if g.GrantCompanion(user, possessionId, nowMillis) == "" {
				g.grantExchange(user, g.CompanionDuplicateExchange[possessionId], nowMillis, GiftTextDuplicateCompanion)
			}
		}
	case model.PossessionTypeCompanionEnhanced:
		for range n {
			if !g.GrantCompanionEnhanced(user, possessionId, nowMillis) {
				companionId := possessionId
				if ref, ok := g.CompanionEnhancedById[possessionId]; ok {
					companionId = ref.CompanionId
				}
				g.grantExchange(user, g.CompanionDuplicateExchange[companionId], nowMillis, GiftTextDuplicateCompanion)
			}
		}
	case model.PossessionTypeParts, model.PossessionTypePartsEnhanced:
		over := int32(0)
		for range n {
			if g.Limits.Parts > 0 && len(user.Parts) >= int(g.Limits.Parts) {
				over++
				continue
			}
			g.GrantParts(user, possessionId, nowMillis)
		}
		g.sendOverflow(user, possessionType, possessionId, over, nowMillis, giftTextId)
	default:
		g.GrantCapped(user, possessionType, possessionId, count, nowMillis, giftTextId)
	}
	if len(user.Ext.GrantOverflow) == start {
		return nil
	}
	return slices.Clone(user.Ext.GrantOverflow[start:])
}

// GrantCapped grants a stackable possession (material, consumable item, gold,
// gacha medal, important item) up to its limit and sends the rest to the gift
// box with giftTextId. Other possession types are granted as GrantPossession
// does. For summons, which grant stackables directly.
func (g *PossessionGranter) GrantCapped(user *UserState, possessionType model.PossessionType, possessionId, count int32, nowMillis int64, giftTextId int32) {
	if g.Rewrite != nil {
		possessionType, possessionId, count = g.Rewrite(possessionType, possessionId, count)
	}
	if have, limit, ok := g.stackLimit(user, possessionType, possessionId); ok && limit > 0 && count > 0 {
		room := max(int64(limit)-have, 0)
		if int64(count) > room {
			// Gifts of at most the limit each, so every one can be claimed once there is room.
			for rest := count - int32(room); rest > 0; rest -= min(rest, limit) {
				g.sendOverflow(user, possessionType, possessionId, min(rest, limit), nowMillis, giftTextId)
			}
			count = int32(room)
		}
		if count == 0 {
			return
		}
	}
	GrantPossession(user, possessionType, possessionId, count)
}

// GrantWeaponCapped grants one weapon, or sends it to the gift box with
// giftTextId when the player holds the most weapons allowed.
func (g *PossessionGranter) GrantWeaponCapped(user *UserState, weaponId int32, nowMillis int64, giftTextId int32) {
	if g.Limits.Weapon > 0 && len(user.Weapons) >= int(g.Limits.Weapon) {
		g.sendOverflow(user, model.PossessionTypeWeapon, weaponId, 1, nowMillis, giftTextId)
		return
	}
	g.GrantWeapon(user, weaponId, nowMillis)
}

// GrantExchangeAs grants duplicate exchange possessions; what would go past a
// limit goes to the gift box with giftTextId.
func (g *PossessionGranter) GrantExchangeAs(user *UserState, exchange []DuplicateExchange, nowMillis int64, giftTextId int32) {
	g.grantExchange(user, exchange, nowMillis, giftTextId)
}

func (g *PossessionGranter) grantExchange(user *UserState, exchange []DuplicateExchange, nowMillis int64, giftTextId int32) {
	for _, ex := range exchange {
		g.GrantCapped(user, ex.PossessionType, ex.PossessionId, ex.Count, nowMillis, giftTextId)
	}
}

// stackLimit is how many of a stackable possession the player holds and its
// MConfig limit; ok is false for possessions without a per-id count.
func (g *PossessionGranter) stackLimit(user *UserState, possessionType model.PossessionType, possessionId int32) (have int64, limit int32, ok bool) {
	switch possessionType {
	case model.PossessionTypeMaterial:
		return int64(user.Materials[possessionId]), g.Limits.Material, true
	case model.PossessionTypeConsumableItem:
		have = int64(user.ConsumableItems[possessionId])
		switch {
		case possessionId == g.GoldConsumableItemId:
			return have, g.Limits.Money, true
		case g.GachaMedalItemIds[possessionId]:
			return have, g.Limits.GachaMedal, true
		}
		return have, g.Limits.ConsumableItem, true
	case model.PossessionTypeImportantItem:
		return int64(user.ImportantItems[possessionId]), g.Limits.ImportantItem, true
	}
	return 0, 0, false
}

// sendOverflow puts count of a possession in the gift box and records it in
// user.Ext.GrantOverflow.
func (g *PossessionGranter) sendOverflow(user *UserState, possessionType model.PossessionType, possessionId, count int32, nowMillis int64, giftTextId int32) {
	if count <= 0 {
		return
	}
	AddGift(user, possessionType, possessionId, count, giftTextId, nowMillis)
	user.Ext.GrantOverflow = append(user.Ext.GrantOverflow, GrantOverflow{
		PossessionType: possessionType,
		PossessionId:   possessionId,
		Count:          count,
	})
	log.Printf("[GrantFull] over the possession limit: type=%d id=%d count=%d -> gift box (text %d)", possessionType, possessionId, count, giftTextId)
}

// AddGift puts an unclaimed gift in the gift box. It expires after
// GiftExpirationMillis like the login bonus gifts.
func AddGift(user *UserState, possessionType model.PossessionType, possessionId, count, giftTextId int32, nowMillis int64) {
	user.Gifts.NotReceived = append(user.Gifts.NotReceived, NotReceivedGiftState{
		GiftCommon: GiftCommonState{
			PossessionType:        int32(possessionType),
			PossessionId:          possessionId,
			Count:                 count,
			GrantDatetime:         nowMillis,
			DescriptionGiftTextId: giftTextId,
		},
		ExpirationDatetime: nowMillis + GiftExpirationMillis,
		UserGiftUuid:       uuid.New().String(),
	})
	live := int32(0)
	for _, gift := range user.Gifts.NotReceived {
		if gift.ExpirationDatetime == 0 || gift.ExpirationDatetime >= nowMillis {
			live++
		}
	}
	user.Notifications.GiftNotReceiveCount = live
}

// TakeGrantOverflow returns what grants in this request sent to the gift box
// because of a possession limit, and clears the list.
func TakeGrantOverflow(user *UserState) []GrantOverflow {
	out := user.Ext.GrantOverflow
	user.Ext.GrantOverflow = nil
	return out
}

// WouldOverflow reports whether granting count of a possession would take the
// player past an MConfig possession limit. For a costume or companion the
// player owns, that is whether its duplicate exchange would.
func (g *PossessionGranter) WouldOverflow(user *UserState, possessionType model.PossessionType, possessionId, count int32) bool {
	if g.Rewrite != nil { // checked as what arrives (Pod Programs > Mods)
		possessionType, possessionId, count = g.Rewrite(possessionType, possessionId, count)
	}
	n := int64(max(count, 1))
	over := func(have int64, limit int32, add int64) bool {
		return limit > 0 && have+add > int64(limit)
	}
	exchangeOver := func(exchange []DuplicateExchange) bool {
		for _, ex := range exchange {
			if have, limit, ok := g.stackLimit(user, ex.PossessionType, ex.PossessionId); ok && over(have, limit, int64(ex.Count)*n) {
				return true
			}
		}
		return false
	}
	switch possessionType {
	case model.PossessionTypeWeapon, model.PossessionTypeWeaponEnhanced:
		return over(int64(len(user.Weapons)), g.Limits.Weapon, n)
	case model.PossessionTypeParts, model.PossessionTypePartsEnhanced:
		return over(int64(len(user.Parts)), g.Limits.Parts, n)
	case model.PossessionTypeCostume, model.PossessionTypeCostumeEnhanced:
		costumeId := possessionId
		if possessionType == model.PossessionTypeCostumeEnhanced {
			if ref, ok := g.CostumeEnhancedById[possessionId]; ok {
				costumeId = ref.CostumeId
			}
		}
		for _, c := range user.Costumes {
			if c.CostumeId == costumeId {
				return exchangeOver(g.CostumeDuplicateExchange[costumeId])
			}
		}
		return false
	case model.PossessionTypeCompanion, model.PossessionTypeCompanionEnhanced:
		companionId := possessionId
		if possessionType == model.PossessionTypeCompanionEnhanced {
			if ref, ok := g.CompanionEnhancedById[possessionId]; ok {
				companionId = ref.CompanionId
			}
		}
		for _, c := range user.Companions {
			if c.CompanionId == companionId {
				return exchangeOver(g.CompanionDuplicateExchange[companionId])
			}
		}
		return false
	}
	have, limit, ok := g.stackLimit(user, possessionType, possessionId)
	return ok && over(have, limit, n)
}

func (g *PossessionGranter) GrantCostume(user *UserState, costumeId int32, nowMillis int64) string {
	for _, row := range user.Costumes {
		if row.CostumeId == costumeId {
			return ""
		}
	}
	if cm, ok := g.CostumeById[costumeId]; ok {
		if _, exists := user.Characters[cm.CharacterId]; !exists {
			user.Characters[cm.CharacterId] = CharacterState{
				CharacterId: cm.CharacterId,
				Level:       1,
			}
		}
	}
	RecordPlayActivity(user, model.PlayHistoryTypeCharacterTypes, nowMillis)
	delete(user.CostumeLevelBonusSeenLevels, costumeId)
	key := uuid.New().String()
	user.Costumes[key] = CostumeState{
		UserCostumeUuid:     key,
		CostumeId:           costumeId,
		Level:               1,
		HeadupDisplayViewId: 1,
		AcquisitionDatetime: nowMillis,
	}
	user.CostumeActiveSkills[key] = CostumeActiveSkillState{
		UserCostumeUuid:     key,
		Level:               1,
		AcquisitionDatetime: nowMillis,
	}

	return key
}

func (g *PossessionGranter) GrantCostumeEnhanced(user *UserState, costumeEnhancedId int32, nowMillis int64) bool {
	template, ok := g.CostumeEnhancedById[costumeEnhancedId]
	if !ok {
		log.Printf("[GrantCostumeEnhanced] unknown costumeEnhancedId=%d, granting base costume", costumeEnhancedId)
		return g.GrantCostume(user, costumeEnhancedId, nowMillis) != ""
	}

	key := g.GrantCostume(user, template.CostumeId, nowMillis)
	if key == "" {
		return false
	}

	costume := user.Costumes[key]
	costume.LimitBreakCount = template.LimitBreakCount
	costume.Level = template.Level
	if thresholds, ok := g.CostumeExpByRarity[g.CostumeById[template.CostumeId].RarityType]; ok {
		costume.Exp = gameutil.MaxLevelExp(thresholds, template.Level)
	} else if g.CostumeExpForLevel != nil { // Bunker's wiring
		costume.Exp = g.CostumeExpForLevel(template.CostumeId, template.Level)
	}
	costume.AwakenCount = template.AwakenCount
	costume.LatestVersion = nowMillis
	user.Costumes[key] = costume

	activeSkill := user.CostumeActiveSkills[key]
	activeSkill.Level = template.ActiveSkillLevel
	activeSkill.LatestVersion = nowMillis
	user.CostumeActiveSkills[key] = activeSkill

	if g.ApplyCostumeAwaken != nil {
		for step := int32(1); step <= template.AwakenCount; step++ {
			g.ApplyCostumeAwaken(user, key, template.CostumeId, step, nowMillis)
		}
	}

	return true
}

func (g *PossessionGranter) GrantCompanion(user *UserState, companionId int32, nowMillis int64) string {
	for _, row := range user.Companions {
		if row.CompanionId == companionId {
			return ""
		}
	}
	RecordPlayActivity(user, model.PlayHistoryTypeCompanionTypes, nowMillis)
	key := uuid.New().String()
	user.Companions[key] = CompanionState{
		UserCompanionUuid:   key,
		CompanionId:         companionId,
		Level:               1,
		HeadupDisplayViewId: 1,
		AcquisitionDatetime: nowMillis,
	}

	return key
}

func (g *PossessionGranter) GrantCompanionEnhanced(user *UserState, companionEnhancedId int32, nowMillis int64) bool {
	template, ok := g.CompanionEnhancedById[companionEnhancedId]
	if !ok {
		log.Printf("[GrantCompanionEnhanced] unknown companionEnhancedId=%d, granting base companion", companionEnhancedId)
		return g.GrantCompanion(user, companionEnhancedId, nowMillis) != ""
	}

	key := g.GrantCompanion(user, template.CompanionId, nowMillis)
	if key == "" {
		return false
	}

	companion := user.Companions[key]
	companion.Level = template.Level
	companion.LatestVersion = nowMillis
	user.Companions[key] = companion

	return true
}

func (g *PossessionGranter) GrantParts(user *UserState, partsId int32, nowMillis int64) {
	ref, ok := g.PartsById[partsId]
	if !ok {
		g.grantBareParts(user, partsId, nowMillis)
		return
	}

	mainStatusId, subs := rollParts(ref)
	g.createParts(user, partsId, ref, mainStatusId, subs, nowMillis)
}

func (g *PossessionGranter) GrantOrSellPartsDrop(user *UserState, partsId int32, raritySet, subCountSet map[int32]bool, nowMillis int64) bool {
	ref, ok := g.PartsById[partsId]
	if !ok {
		g.grantBareParts(user, partsId, nowMillis)
		return false
	}

	mainStatusId, subs := rollParts(ref)

	rarity := ref.RarityType
	subCount := int32(len(subs))
	if price, ok := g.PartsSellPriceL1ByRarity[rarity]; ok && raritySet[rarity] && subCountSet[subCount] {
		user.ConsumableItems[g.GoldConsumableItemId] += price
		log.Printf("[GrantParts] auto-sold partsId=%d rarity=%d subs=%d -> %d gold", partsId, rarity, subCount, price)
		return true
	}

	g.createParts(user, partsId, ref, mainStatusId, subs, nowMillis)

	return false
}

func (g *PossessionGranter) grantBareParts(user *UserState, partsId int32, nowMillis int64) {
	key := uuid.New().String()
	user.Parts[key] = PartsState{
		UserPartsUuid:       key,
		PartsId:             partsId,
		Level:               1,
		AcquisitionDatetime: nowMillis,
	}
	log.Printf("[GrantParts] unknown partsId=%d, granted without abilities", partsId)
}

func rollParts(ref PartsRef) (int32, []partslottery.SubStatus) {
	var mainStatusId int32
	// Every m_parts row has a main lottery group of tier 1-4 and slot 1-6;
	// RollMainStatusId has no answer for any other.
	if tier, slot := ref.PartsStatusMainLotteryGroupId/10, ref.PartsStatusMainLotteryGroupId%10; tier >= 1 && tier <= 4 && slot >= 1 && slot <= 6 {
		mainStatusId = partslottery.RollMainStatusId(ref.PartsStatusMainLotteryGroupId)
	}

	count := memoirInitialSubStatusCount(partslottery.RollInitialSubStatusCount(ref.PartsInitialLotteryId))
	return mainStatusId, rollSubStatuses(ref.PartsStatusSubLotteryGroupId, count, nil)
}

// rollSubStatuses draws up to count sub-statuses whose stats are not in taken
// nor repeated.
func rollSubStatuses(subLotteryGroupId, count int32, taken []partslottery.Stat) []partslottery.SubStatus {
	subs := make([]partslottery.SubStatus, 0, count)
	for range count {
		sub, ok := partslottery.RollSubStatus(subLotteryGroupId, taken)
		if !ok {
			break
		}
		subs = append(subs, sub)
		taken = append(taken, sub.Stat)
	}
	return subs
}

func NewPartsStatusSub(userPartsUuid string, statusIndex int32, sub partslottery.SubStatus, nowMillis int64) PartsStatusSubState {
	return PartsStatusSubState{
		UserPartsUuid:           userPartsUuid,
		StatusIndex:             statusIndex,
		PartsStatusSubLotteryId: sub.LotteryId,
		Level:                   1,
		StatusKindType:          int32(sub.Stat.Kind),
		StatusCalculationType:   int32(sub.Stat.Calculation),
		StatusChangeValue:       sub.Value,
		LatestVersion:           nowMillis,
	}
}

func (g *PossessionGranter) createParts(user *UserState, partsId int32, ref PartsRef, mainStatusId int32, subs []partslottery.SubStatus, nowMillis int64) {
	if _, exists := user.PartsGroupNotes[ref.PartsGroupId]; !exists {
		user.PartsGroupNotes[ref.PartsGroupId] = PartsGroupNoteState{
			PartsGroupId:             ref.PartsGroupId,
			FirstAcquisitionDatetime: nowMillis,
			LatestVersion:            nowMillis,
		}
		RecordPlayActivity(user, model.PlayHistoryTypeMemoirTypes, nowMillis)
	}
	key := uuid.New().String()
	user.Parts[key] = PartsState{
		UserPartsUuid:       key,
		PartsId:             partsId,
		Level:               1,
		PartsStatusMainId:   mainStatusId,
		AcquisitionDatetime: nowMillis,
	}

	for i, sub := range subs {
		statusIndex := int32(i) + 1
		user.PartsStatusSubs[PartsStatusSubKey{UserPartsUuid: key, StatusIndex: statusIndex}] = NewPartsStatusSub(key, statusIndex, sub, nowMillis)
	}

	log.Printf("[GrantParts] partsId=%d group=%d rarity=%d subs=%d", partsId, ref.PartsGroupId, ref.RarityType, len(subs))
}

func (g *PossessionGranter) GrantWeapon(user *UserState, weaponId int32, nowMillis int64) {
	key := uuid.New().String()
	user.Weapons[key] = WeaponState{
		UserWeaponUuid:      key,
		WeaponId:            weaponId,
		Level:               1,
		AcquisitionDatetime: nowMillis,
	}
	if _, exists := user.WeaponNotes[weaponId]; !exists {
		user.WeaponNotes[weaponId] = WeaponNoteState{
			WeaponId:                 weaponId,
			MaxLevel:                 1,
			MaxLimitBreakCount:       0,
			FirstAcquisitionDatetime: nowMillis,
			LatestVersion:            nowMillis,
		}
		RecordPlayActivity(user, model.PlayHistoryTypeWeaponTypes, nowMillis)
	}
	weapon, ok := g.WeaponById[weaponId]
	if !ok {
		return
	}

	g.populateWeaponSkillsAbilities(user, key, weapon)
	if g.unlockWeaponStories(user, weaponId, weapon, nowMillis) {
		g.LastChangedStoryWeaponIds = append(g.LastChangedStoryWeaponIds, weaponId)
	}
}

func (g *PossessionGranter) unlockWeaponStories(user *UserState, weaponId int32, weapon WeaponRef, nowMillis int64) bool {
	if weapon.WeaponStoryReleaseConditionGroupId == 0 {
		return false
	}

	changed := false
	for _, cond := range g.ReleaseConditions[weapon.WeaponStoryReleaseConditionGroupId] {
		switch cond.WeaponStoryReleaseConditionType {
		case model.WeaponStoryReleaseConditionTypeAcquisition:
			if grantWeaponStoryUnlock(user, weaponId, cond.StoryIndex, nowMillis) {
				changed = true
			}
		case model.WeaponStoryReleaseConditionTypeQuestClear:
			if qs, ok := user.Quests[cond.ConditionValue]; ok && qs.QuestStateType == model.UserQuestStateTypeCleared {
				if grantWeaponStoryUnlock(user, weaponId, cond.StoryIndex, nowMillis) {
					changed = true
				}
			}
		}
	}

	return changed
}

func (g *PossessionGranter) SyncWeaponStories(user *UserState, nowMillis int64) {
	for _, w := range user.Weapons {
		if weapon, ok := g.WeaponById[w.WeaponId]; ok {
			g.unlockWeaponStories(user, w.WeaponId, weapon, nowMillis)
		}
	}
}

func (g *PossessionGranter) populateWeaponSkillsAbilities(user *UserState, weaponUuid string, weapon WeaponRef) {
	if slots, ok := g.WeaponSkillSlots[weapon.WeaponSkillGroupId]; ok {
		skills := make([]WeaponSkillState, len(slots))
		for i, slot := range slots {
			skills[i] = WeaponSkillState{
				UserWeaponUuid: weaponUuid,
				SlotNumber:     slot,
				Level:          1,
			}
		}
		user.WeaponSkills[weaponUuid] = skills
	}
	if slots, ok := g.WeaponAbilitySlots[weapon.WeaponAbilityGroupId]; ok {
		abilities := make([]WeaponAbilityState, len(slots))
		for i, slot := range slots {
			abilities[i] = WeaponAbilityState{
				UserWeaponUuid: weaponUuid,
				SlotNumber:     slot,
				Level:          1,
			}
		}
		user.WeaponAbilities[weaponUuid] = abilities
	}
}

func GrantWeaponStoryUnlock(user *UserState, weaponId, storyIndex int32, nowMillis int64) bool {
	return grantWeaponStoryUnlock(user, weaponId, storyIndex, nowMillis)
}

func grantWeaponStoryUnlock(user *UserState, weaponId, storyIndex int32, nowMillis int64) bool {
	hasWeapon := false
	for _, row := range user.Weapons {
		if row.WeaponId == weaponId {
			hasWeapon = true
			break
		}
	}
	if !hasWeapon {
		log.Printf("[grantWeaponStoryUnlock] skipping weaponId=%d (weapon not in user.Weapons)", weaponId)
		return false
	}
	if user.WeaponStories == nil {
		user.WeaponStories = make(map[int32]WeaponStoryState)
	}
	cur := user.WeaponStories[weaponId]
	if storyIndex <= cur.ReleasedMaxStoryIndex {
		return false
	}
	user.WeaponStories[weaponId] = WeaponStoryState{
		WeaponId:              weaponId,
		ReleasedMaxStoryIndex: storyIndex,
		LatestVersion:         nowMillis,
	}
	return true
}

func EnsureDefaultDeck(user *UserState, nowMillis int64) {
	if len(user.Costumes) == 0 || len(user.Decks) > 0 {
		return
	}

	const rionCostumeId = int32(10100)
	const rionWeaponId = int32(101001)

	var costumeUuid, weaponUuid string
	for k, v := range user.Costumes {
		if v.CostumeId == rionCostumeId {
			costumeUuid = k
			break
		}
	}
	for k, v := range user.Weapons {
		if v.WeaponId == rionWeaponId {
			weaponUuid = k
			break
		}
	}

	dcUuid := uuid.New().String()
	user.DeckCharacters[dcUuid] = DeckCharacterState{
		UserDeckCharacterUuid: dcUuid,
		UserCompanionUuid:     "",
		UserCostumeUuid:       costumeUuid,
		MainUserWeaponUuid:    weaponUuid,
		Power:                 100,
		LatestVersion:         nowMillis,
	}
	user.Decks[DeckKey{DeckType: model.DeckTypeQuest, UserDeckNumber: 1}] = DeckState{
		DeckType:                model.DeckTypeQuest,
		UserDeckNumber:          1,
		UserDeckCharacterUuid01: dcUuid,
		Name:                    "Deck 1",
		Power:                   PlaceholderDeckPower,
		LatestVersion:           nowMillis,
	}

	if _, exists := user.DeckTypeNotes[model.DeckTypeQuest]; !exists {
		user.DeckTypeNotes[model.DeckTypeQuest] = DeckTypeNoteState{
			DeckType:      model.DeckTypeQuest,
			MaxDeckPower:  PlaceholderDeckPower,
			LatestVersion: nowMillis,
		}
	}
}

func FirstSortedKey[V any](m map[string]V) string {
	if len(m) == 0 {
		return ""
	}
	keys := make([]string, 0, len(m))
	for k := range m {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	return keys[0]
}

// Placement changes retain the character rows whose force the client last refreshed.
func placedDeckCharacters(user *UserState, deck DeckState, slots []DeckCharacterInput) ([3]string, bool) {
	available := [3]string{deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03}
	var placed [3]string
	for i, slot := range slots[:min(len(slots), len(placed))] {
		if slot.UserCostumeUuid == "" {
			continue
		}
		for j, id := range available {
			ch, found := user.DeckCharacters[id]
			if id != "" && found && ch.UserCostumeUuid == slot.UserCostumeUuid &&
				ch.MainUserWeaponUuid == slot.MainUserWeaponUuid && ch.UserCompanionUuid == slot.UserCompanionUuid &&
				ch.UserThoughtUuid == slot.UserThoughtUuid && ch.DressupCostumeId == slot.DressupCostumeId &&
				slices.Equal(user.DeckSubWeapons[id], slot.SubWeaponUuids) && slices.Equal(user.DeckParts[id], slot.PartsUuids) {
				placed[i], available[j] = id, ""
				break
			}
		}
		if placed[i] == "" {
			return placed, false
		}
	}
	return placed, available == [3]string{}
}

func ApplyDeckReplacement(user *UserState, deckType model.DeckType, userDeckNumber int32, slots []DeckCharacterInput, nowMillis int64) {
	slots = closeDeckGaps(slots) // Bunker: no empty slot before a filled one (bunker_deck_gaps.go)
	deckKey := DeckKey{DeckType: deckType, UserDeckNumber: userDeckNumber}
	deck := user.Decks[deckKey]
	deck.DeckType = deckType
	deck.UserDeckNumber = userDeckNumber
	if deck.Name == "" {
		deck.Name = fmt.Sprintf("Deck %d", userDeckNumber)
	}
	if deck.Power == 0 {
		deck.Power = PlaceholderDeckPower
	}
	if placed, ok := placedDeckCharacters(user, deck, slots); ok {
		deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03 = placed[0], placed[1], placed[2]
		deck.LatestVersion = nowMillis
		user.Decks[deckKey] = deck
		return
	}

	for _, oldUuid := range []string{deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03} {
		if oldUuid == "" {
			continue
		}
		delete(user.DeckCharacters, oldUuid)
		delete(user.DeckSubWeapons, oldUuid)
		delete(user.DeckParts, oldUuid)
	}

	var newUuids [3]string
	for i := range 3 {
		if i >= len(slots) || slots[i].UserCostumeUuid == "" {
			continue
		}
		slot := slots[i]
		dcUuid := uuid.New().String()
		user.DeckCharacters[dcUuid] = DeckCharacterState{
			UserDeckCharacterUuid: dcUuid,
			UserCostumeUuid:       slot.UserCostumeUuid,
			MainUserWeaponUuid:    slot.MainUserWeaponUuid,
			UserCompanionUuid:     slot.UserCompanionUuid,
			UserThoughtUuid:       slot.UserThoughtUuid,
			DressupCostumeId:      slot.DressupCostumeId,
			LatestVersion:         nowMillis,
		}
		user.DeckSubWeapons[dcUuid] = slot.SubWeaponUuids
		user.DeckParts[dcUuid] = slot.PartsUuids
		newUuids[i] = dcUuid
	}

	deck.UserDeckCharacterUuid01 = newUuids[0]
	deck.UserDeckCharacterUuid02 = newUuids[1]
	deck.UserDeckCharacterUuid03 = newUuids[2]
	deck.LatestVersion = nowMillis
	user.Decks[deckKey] = deck
}

func RemoveDeckData(user *UserState, deckType model.DeckType, userDeckNumber int32) {
	deckKey := DeckKey{DeckType: deckType, UserDeckNumber: userDeckNumber}
	deck, ok := user.Decks[deckKey]
	if !ok {
		return
	}
	for _, dcUuid := range []string{deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03} {
		if dcUuid == "" {
			continue
		}
		delete(user.DeckCharacters, dcUuid)
		delete(user.DeckSubWeapons, dcUuid)
		delete(user.DeckParts, dcUuid)
	}
	delete(user.Decks, deckKey)
}

func ReadDeckSlots(user *UserState, deckType model.DeckType, userDeckNumber int32) []DeckCharacterInput {
	deckKey := DeckKey{DeckType: deckType, UserDeckNumber: userDeckNumber}
	deck, ok := user.Decks[deckKey]
	if !ok {
		return nil
	}
	slots := make([]DeckCharacterInput, 3)
	for i, dcUuid := range []string{deck.UserDeckCharacterUuid01, deck.UserDeckCharacterUuid02, deck.UserDeckCharacterUuid03} {
		if dcUuid == "" {
			continue
		}
		dc, ok := user.DeckCharacters[dcUuid]
		if !ok {
			continue
		}
		slots[i] = DeckCharacterInput{
			UserCostumeUuid:    dc.UserCostumeUuid,
			MainUserWeaponUuid: dc.MainUserWeaponUuid,
			SubWeaponUuids:     user.DeckSubWeapons[dcUuid],
			PartsUuids:         user.DeckParts[dcUuid],
			UserCompanionUuid:  dc.UserCompanionUuid,
			UserThoughtUuid:    dc.UserThoughtUuid,
			DressupCostumeId:   dc.DressupCostumeId,
		}
	}
	return slots
}
