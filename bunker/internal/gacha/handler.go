package gacha

import (
	"fmt"
	"math/rand"

	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/gameutil"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
)

type DrawResult struct {
	Items               []DrawnItem
	BonusItems          map[int]DrawnItem
	Bonuses             []store.GachaBonusEntry
	DuplicateInfos      []DuplicateInfo
	BonusDuplicateInfos []DuplicateInfo
	MedalBonus          int32
}

type DuplicateInfo struct {
	Index   int
	Grade   int32
	Bonuses []model.DupExchangeEntry
}

type GachaHandler struct {
	Pool        *masterdata.GachaCatalog
	Config      *masterdata.GameConfig
	Granter     *store.PossessionGranter
	MedalInfo   map[int32]masterdata.GachaMedalInfo
	DupExchange map[int32][]model.DupExchangeEntry
}

func NewGachaHandler(
	pool *masterdata.GachaCatalog,
	config *masterdata.GameConfig,
	granter *store.PossessionGranter,
	medalInfo map[int32]masterdata.GachaMedalInfo,
	dupExchange map[int32][]model.DupExchangeEntry,
) *GachaHandler {
	return &GachaHandler{
		Pool:        pool,
		Config:      config,
		Granter:     granter,
		MedalInfo:   medalInfo,
		DupExchange: dupExchange,
	}
}

func (h *GachaHandler) HandleDraw(
	user *store.UserState,
	entry store.GachaCatalogEntry,
	phaseId int32,
	execCount int32,
) (*DrawResult, error) {
	phase, err := findPhase(entry, phaseId)
	if err != nil {
		return nil, err
	}

	if entry.GachaId == masterdata.AllInOneID && (phase.PhaseId != phaseId || execCount != 1 || len(h.Pool.AllInOne) == 0) {
		return nil, fmt.Errorf("invalid All in One draw")
	}
	if entry.JumpstartHours > 0 {
		if _, _, open := masterdata.JumpstartWindow(entry, user, gametime.NowMillis()); !open {
			return nil, fmt.Errorf("gacha %d: Jumpstart is closed", entry.GachaId)
		}
	}
	// Capped campaigns price one execution at a time. A batch would
	// otherwise give only one guaranteed last slot across multiple tens.
	if (entry.MaxDraws > 0 || entry.BannerAssetName == "limited_162" || masterdata.IsDatedJPSummon(entry)) && (phase.PhaseId != phaseId || execCount != 1 || entry.DrawLimitReached(user, phase.DrawCount)) {
		return nil, fmt.Errorf("gacha %d: invalid execution or campaign limit reached", entry.GachaId)
	}

	// Each Japanese option prices one execution with its own guarantee,
	// extras and cycle limit. Reject batch requests before charging gems.
	if entry.JapaneseCampaign {
		_, _, limit := masterdata.JapaneseTerms(entry)
		if phase.PhaseId != phaseId || execCount != 1 || (limit > 0 && user.Gacha.BannerStates[entry.GachaId].LoopCount >= limit) {
			return nil, fmt.Errorf("gacha %d: invalid execution or cycle limit reached", entry.GachaId)
		}
	}
	// Bunker: a multi-step summon's loop limit from its notice (bunker_summon_rules.go).
	if entry.GachaModeType == model.GachaModeStepup && masterdata.StepLoopsDone(entry.GachaId, user.Gacha.BannerStates[entry.GachaId].LoopCount) {
		return nil, fmt.Errorf("gacha %d: loop limit reached", entry.GachaId)
	}

	// A multi-step summon draws only its current step.
	if entry.GachaModeType == model.GachaModeStepup {
		if step := CurrentStep(entry, user.Gacha.BannerStates[entry.GachaId]); phase.StepNumber != step {
			return nil, fmt.Errorf("gacha %d: step %d drawn on step %d", entry.GachaId, phase.StepNumber, step)
		}
	}

	// Options with a limit (free once a day, one-time guaranteed). Multi-step
	// summons limit each step through their step number instead.
	limited := phase.LimitExecCount > 0 && entry.GachaModeType != model.GachaModeStepup
	var used int32
	if limited {
		used = ExecCount(user, entry, phase.PhaseId)
		if int64(used)+int64(execCount) > int64(phase.LimitExecCount) {
			return nil, fmt.Errorf("gacha %d phase %d: limit of %d reached", entry.GachaId, phase.PhaseId, phase.LimitExecCount)
		}
	}

	// A count the option does not allow, or one whose price or draws do not
	// fit in an int32 (a negative price would draw for free), is refused
	// (Lunar Tear 212ddfc).
	if execCount < 1 || (phase.LimitExecCount > 0 && execCount > phase.LimitExecCount) {
		return nil, fmt.Errorf("gacha %d phase %d: invalid execCount %d", entry.GachaId, phase.PhaseId, execCount)
	}
	totalCost, costFits := gameutil.MulInt32(phase.Price, execCount)
	totalDraws, drawsFit := gameutil.MulInt32(phase.DrawCount, execCount)
	if !costFits || !drawsFit || totalCost<0 || totalDraws<=0 || totalDraws>10000 {
		return nil, fmt.Errorf("gacha %d phase %d: execCount %d overflows", entry.GachaId, phase.PhaseId, execCount)
	}

	if err := checkBoxDraw(user, entry, int(totalDraws), gametime.NowMillis()); err != nil {
		return nil, err
	}

	// DeductPrice checks the balance before it changes anything, so a failed
	// payment leaves the user as it was.
	if totalCost > 0 {
		if err := store.DeductPrice(user, phase.PriceType, phase.PriceId, totalCost); err != nil {
			return nil, fmt.Errorf("gacha %d phase %d: %w", entry.GachaId, phase.PhaseId, err)
		}
	}

	drawCount := int(totalDraws)
	nowMillis := gametime.NowMillis()

	// Bunker limits daily options per phase (ExecCount) rather than upstream's
	// once-a-day check on the whole summon, so a free daily option does not
	// lock the summon's paid options; LastDrawDatetime is still recorded.
	bs := user.Gacha.BannerStates[entry.GachaId]
	bs.GachaId = entry.GachaId
	bs.LastDrawDatetime = nowMillis

	var items []DrawnItem

	prizes, prizeBox := masterdata.PrizeBoxFor(entry.GachaId)
	eventBox, _, isEventBox := masterdata.EventSummonFor(entry.GachaId)
	switch {
	case entry.GachaId == masterdata.AllInOneID:
		items = drawAllInOne(h.Pool.AllInOneFor(user.Ext.AllInOne), drawCount)
	case isEventBox:
		items = drawEventBox(&bs, eventBox, masterdata.EventSummonUnlimited(), drawCount) // an event's summon
	case prizeBox:
		items = drawPrizeBox(&bs, prizes, drawCount) // Mama's Dream, on the chapter tab
	case entry.GachaLabelType == model.GachaLabelPremium:
		items = h.drawPremium(entry, phase, drawCount)
	case entry.GachaLabelType == model.GachaLabelChapter, entry.GachaLabelType == model.GachaLabelRecycle:
		if len(entry.BoxContents) > 0 {
			items = drawFixedBox(user, entry, &bs, drawCount, nowMillis)
		} else {
			items = h.drawMaterial(drawCount)
		}
	case entry.GachaLabelType == model.GachaLabelEvent:
		items = h.drawBox(&bs, drawCount)
	default:
		items = h.drawPremium(entry, phase, drawCount)
	}

	// Guarantees that depend on the player: a ★★★★ character they don't own.
	rule, ruled := masterdata.PhaseRuleFor(phase.PhaseId)
	if ruled {
		if bp := h.Pool.BannerPools[entry.GachaId].AsOf(masterdata.GeneralPoolTime()); bp != nil {
			applyOwnedRules(user, items, bp, h.Pool, rule, int(phase.FixedCount))
		}
	}
	if !prizeBox && !isEventBox && entry.GachaId != masterdata.AllInOneID {
		if (entry.JapaneseCampaign || entry.JumpstartHours > 0 || masterdata.IsDatedJPSummon(entry)) && ruled && phase.FixedCount > 0 {
			h.applyJapaneseNoDuplicateFourStar(user, entry, items, rule, int(phase.FixedCount))
		} else {
			h.applyNoDuplicateFourStar(user, entry, items)
		}
	}

	if entry.GachaModeType == model.GachaModeStepup {
		bs.StepNumber = CurrentStep(entry, bs) + 1
		if bs.StepNumber > entry.MaxStepNumber {
			bs.StepNumber = 1
			bs.LoopCount++
		}
	}

	var medalBonus int32
	if entry.GachaMedalId != 0 {
		medalBonus = int32(drawCount)
	} else if entry.JapaneseCampaign {
		medalBonus = masterdata.JapaneseMedalBonus(entry)
	}
	if medalBonus > 0 {
		bs.MedalCount = min(bs.MedalCount+medalBonus, h.medalCountCap())
	}

	bs.DrawCount += int32(drawCount)
	user.Gacha.BannerStates[entry.GachaId] = bs
	if limited {
		if user.Ext.GachaExec == nil {
			user.Ext.GachaExec = map[int32]store.GachaExecState{}
		}
		user.Ext.GachaExec[phase.PhaseId] = store.GachaExecState{
			Count: used + execCount, Day: gametime.SummonDay(nowMillis, entry.JapanDaily),
			Total: masterdata.TotalLimit(phase.PhaseId), // Bunker: bunker_summon_rules.go
		}
	}

	dupInfos := h.grantItems(user, items, nowMillis, entry.GachaId)
	if ruled {
		awakenGranted(user, items, rule)
	}

	var bonusMap map[int]DrawnItem
	if entry.GachaId != masterdata.AllInOneID {
		bonusMap = h.generateBonusItems(entry, items)
	}
	bonusSlice := make([]DrawnItem, 0, len(bonusMap))
	for _, b := range bonusMap {
		bonusSlice = append(bonusSlice, b)
	}
	bonusDupInfos := h.grantItems(user, bonusSlice, nowMillis, entry.GachaId)

	result := &DrawResult{
		Items:               items,
		BonusItems:          bonusMap,
		DuplicateInfos:      dupInfos,
		BonusDuplicateInfos: bonusDupInfos,
		MedalBonus:          medalBonus,
	}

	for _, p := range phase.Bonuses {
		h.Granter.GrantCapped(user, model.PossessionType(p.PossessionType), p.PossessionId, p.Count, nowMillis, store.GiftTextSummons)
		result.Bonuses = append(result.Bonuses, p)
	}

	if medalBonus > 0 && entry.MedalConsumableItemId != 0 {
		h.Granter.GrantCapped(user, model.PossessionTypeConsumableItem, entry.MedalConsumableItemId, medalBonus, nowMillis, store.GiftTextSummons)
		h.applyPityRewards(user, entry, nowMillis)
	}

	return result, nil
}

// medalCountCap is MConfig POSSESSION_COUNT_LIMIT_GACHA_MEDAL.
func (h *GachaHandler) medalCountCap() int32 {
	if h.Config != nil && h.Config.PossessionCountLimitGachaMedal > 0 {
		return h.Config.PossessionCountLimitGachaMedal
	}
	return model.MedalCountCap
}

func (h *GachaHandler) HandleResetBox(
	user *store.UserState,
	entry store.GachaCatalogEntry,
) error {
	if box, _, ok := masterdata.EventSummonFor(entry.GachaId); ok {
		return resetEventBox(user, box) // Level Up / Prize Replenishment
	}
	if len(entry.BoxContents) > 0 && !canResetBox(user, entry, gametime.NowMillis()) {
		return fmt.Errorf("gacha %d: the box can be reset once its targets are drawn", entry.GachaId)
	}
	bs := user.Gacha.BannerStates[entry.GachaId]
	bs.BoxDrewCounts = make(map[int32]int32)
	if bs.BoxNumber < 1 {
		bs.BoxNumber = 1
	}
	bs.BoxNumber++
	user.Gacha.BannerStates[entry.GachaId] = bs
	return nil
}

func clampDailyDraw(lastDate, todayStart int64, currentCount, maxCount, requested int32) (clamped, newCount int32, reset bool) {
	if lastDate < todayStart {
		currentCount = 0
		reset = true
	}
	remaining := maxCount - currentCount
	if remaining <= 0 {
		return 0, currentCount, reset
	}
	if requested > remaining {
		requested = remaining
	}
	return requested, currentCount + requested, reset
}

// HandleRewardDraw spins the Special Gift Roulette count times (within the
// daily limit) and returns the free gems of each spin.
func (h *GachaHandler) HandleRewardDraw(
	user *store.UserState,
	count int32,
) ([]int32, error) {
	nowMillis := gametime.NowMillis()
	todayStart := gametime.StartOfDayMillis()

	maxCount := h.Config.RewardGachaDailyMaxCount
	if maxCount <= 0 {
		maxCount = model.DefaultDailyDrawLimit
	}

	clamped, newCount, _ := clampDailyDraw(
		user.Gacha.LastRewardDrawDate, todayStart,
		user.Gacha.TodaysCurrentDrawCount, maxCount, count,
	)
	if clamped <= 0 {
		return nil, fmt.Errorf("daily reward draw limit reached")
	}

	gems := make([]int32, 0, clamped)
	for range clamped {
		won := DrawRoulette(CurrentRouletteRates(), rand.Intn)
		store.GrantPossession(user, model.PossessionTypeFreeGem, 0, won)
		gems = append(gems, won)
	}

	user.Gacha.TodaysCurrentDrawCount = newCount
	user.Gacha.DailyMaxCount = maxCount
	user.Gacha.LastRewardDrawDate = nowMillis
	user.Gacha.RewardAvailable = newCount < maxCount

	return gems, nil
}

func (h *GachaHandler) drawPremium(entry store.GachaCatalogEntry, phase store.GachaPricePhaseEntry, count int) []DrawnItem {
	cfg := Rates()
	fixedMin := phase.FixedRarityMin
	fixedCount := int(phase.FixedCount)
	if fixedCount > 0 && fixedMin < cfg.GuaranteedRarity() {
		fixedMin = cfg.GuaranteedRarity()
	}

	bp := h.Pool.BannerPools[entry.GachaId].AsOf(masterdata.GeneralPoolTime()) // Bunker: the general pool so far
	if bp == nil {
		bp = &masterdata.BannerPool{
			CostumesByRarity: h.Pool.CostumesByRarity,
			WeaponsByRarity:  h.Pool.WeaponsByRarity,
		}
	}

	rateMultiplier := 1.0
	if entry.GachaModeType == model.GachaModeStepup && cfg.StepUpBoost {
		switch phase.StepNumber {
		case 1, 3:
			rateMultiplier = model.StepUpRateBoost
		case 5:
			rateMultiplier = model.StepUpRateMaxBoost
		}
	}

	// A summon's recovered rules set its ★4 rate and what its guaranteed slot gives.
	rule, ruled := masterdata.PhaseRuleFor(phase.PhaseId)
	items := DrawPremium(bp.ForPhase(rule), count, fixedMin, fixedCount, ruleRate(rule, ruled, rateMultiplier))
	if ruled {
		applyGuarantee(items, bp, h.Pool, rule, fixedCount)
	}
	return items
}

func (h *GachaHandler) drawMaterial(count int) []DrawnItem {
	return DrawReward(h.Pool.Materials, count)
}

func (h *GachaHandler) drawBox(bs *store.GachaBannerState, count int) []DrawnItem {
	if bs.BoxDrewCounts == nil {
		bs.BoxDrewCounts = make(map[int32]int32)
	}

	boxItems := h.buildBoxPool()
	for i := range boxItems {
		boxItems[i].DrewCount = bs.BoxDrewCounts[boxItems[i].PossessionId]
	}

	result := DrawBox(boxItems, count)

	for _, item := range result {
		bs.BoxDrewCounts[item.PossessionId]++
	}

	return result
}

func (h *GachaHandler) buildBoxPool() []BoxItem {
	var items []BoxItem
	for _, mat := range h.Pool.Materials {
		items = append(items, BoxItem{
			PossessionType: mat.PossessionType,
			PossessionId:   mat.PossessionId,
			RarityType:     mat.RarityType,
			Count:          1,
			MaxCount:       model.BoxItemDefaultMax,
		})
		if len(items) >= model.BoxPoolMaxItems {
			break
		}
	}
	if len(items) < model.BoxPoolMinItems {
		items = append(items, BoxItem{
			PossessionType: int32(model.PossessionTypeMaterial),
			PossessionId:   model.BoxFallbackItemId,
			RarityType:     model.RarityNormal,
			Count:          1,
			MaxCount:       model.BoxFallbackItemMax,
		})
	}
	return items
}

func (h *GachaHandler) grantItems(user *store.UserState, items []DrawnItem, nowMillis int64, gachaId int32) []DuplicateInfo {
	var dupInfos []DuplicateInfo
	for i, item := range items {
		switch model.PossessionType(item.PossessionType) {
		case model.PossessionTypeCostume:
			if dup, ok := h.tryCostumeDupExchange(user, item, i, nowMillis, gachaId); ok {
				dupInfos = append(dupInfos, dup)
				continue
			}
			h.Granter.GrantCostume(user, item.PossessionId, nowMillis)
		case model.PossessionTypeWeapon:
			h.Granter.GrantWeaponCapped(user, item.PossessionId, nowMillis, store.GiftTextSummons)
		case model.PossessionTypeCompanion:
			// Variation companions use the same duplicate exchange as quest rewards.
			h.Granter.GrantFullAs(user, model.PossessionTypeCompanion, item.PossessionId, item.Count, nowMillis, store.GiftTextSummons)
		default:
			if item.PossessionType != 0 {
				h.Granter.GrantCapped(user, model.PossessionType(item.PossessionType), item.PossessionId, max(item.Count, 1), nowMillis, store.GiftTextSummons)
			}
		}
	}
	return dupInfos
}

func (h *GachaHandler) tryCostumeDupExchange(user *store.UserState, item DrawnItem, index int, nowMillis int64, gachaId int32) (DuplicateInfo, bool) {
	for _, c := range user.Costumes {
		if c.CostumeId == item.PossessionId {
			grade := repeatGrade(gachaId, rand.Intn)
			exchanges := gradedExchange(h.DupExchange[item.PossessionId], grade) // Bunker: the original's prize ranks (bunker_dup_grade.go)
			for _, ex := range exchanges {
				h.Granter.GrantCapped(user, model.PossessionType(ex.PossessionType), ex.PossessionId, ex.Count, nowMillis, store.GiftTextSummons)
			}
			return DuplicateInfo{Index: index, Grade: grade, Bonuses: exchanges}, true
		}
	}
	return DuplicateInfo{}, false
}

func (h *GachaHandler) generateBonusItems(entry store.GachaCatalogEntry, mainItems []DrawnItem) map[int]DrawnItem {
	bonus := make(map[int]DrawnItem)
	for i, item := range mainItems {
		if item.PossessionType != int32(model.PossessionTypeCostume) {
			continue
		}
		wid, ok := h.Pool.CostumeWeaponMap[item.PossessionId]
		if !ok {
			continue
		}
		w, ok := h.Pool.WeaponById[wid]
		if !ok {
			continue
		}
		bonus[i] = DrawnItem{
			PossessionType: w.PossessionType,
			PossessionId:   w.PossessionId,
			RarityType:     w.RarityType,
		}
	}
	return bonus
}

func findPhase(entry store.GachaCatalogEntry, phaseId int32) (store.GachaPricePhaseEntry, error) {
	for _, p := range entry.PricePhases {
		if p.PhaseId == phaseId {
			return p, nil
		}
	}
	return store.GachaPricePhaseEntry{}, fmt.Errorf("unknown phase %d for gacha %d", phaseId,entry.GachaId)
}

// ExecCount is how many times the user has drawn a limited price option; a
// daily summon's count is for the current game day only.
func ExecCount(user *store.UserState, entry store.GachaCatalogEntry, phaseId int32) int32 {
	if entry.MaxDraws > 0 {
		for _, p := range entry.PricePhases {
			if p.PhaseId == phaseId && entry.DrawLimitReached(user, p.DrawCount) {
				return p.LimitExecCount
			}
		}
	}
	if entry.SharedDrawId != 0 || entry.JapanDaily {
		return entry.DailyDrawUses(user, phaseId, gametime.SummonDay(gametime.NowMillis(), entry.JapanDaily))
	}
	st := user.Ext.GachaExec[phaseId]
	if entry.GachaAutoResetType == model.GachaAutoResetDaily && st.Day != gametime.StartOfDay(gametime.NowMillis()) {
		return 0
	}
	// Keep an existing free pull from the older daily version of festival Vol. 1.
	// Optional JP campaigns already counted the whole run before their
	// phase metadata was shared with JP Calendar. Keep those used draws.
	if masterdata.TotalLimit(phaseId) && !st.Total && entry.GachaId != 9000082 && !entry.JapaneseCampaign {
		return 0 // Bunker: a count from when the limit was per day (bunker_summon_rules.go)
	}
	return st.Count
}
