package main

import (
	"bytes"
	"errors"
	"os"
	"reflect"
	"strings"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"
	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/masterdata"
	"lunar-tear/server/internal/masterdata/memorydb"
	"lunar-tear/server/internal/missions"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"
)

type sessionTest struct {
	t *testing.T
	*engine
	last   []byte
	writes int
	fail   bool
}

func fixture(t *testing.T) *sessionTest {
	t.Helper()
	path := os.Getenv("REIN_TEST_MASTER")
	if path == "" {
		t.Skip("requires test/fixture.py")
	}
	f, err := os.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { f.Close() })
	info, err := f.Stat()
	if err != nil {
		t.Fatal(err)
	}
	if err = memorydb.InitSource(f, info.Size()); err != nil {
		t.Fatal(err)
	}
	h, err := runtime.NewEmbeddedHolder()
	if err != nil {
		t.Fatal(err)
	}
	u := store.SeedUserState(1, "nx-local", 1700000000000, model.DefaultPlatform)
	u.EnsureMaps()
	s := &sessionTest{t: t}
	s.engine = makeEngine(&repo{u: *u}, h, s.commit)
	return s
}
func (s *sessionTest) commit(raw []byte) error {
	if s.fail {
		return errors.New("injected full card")
	}
	s.writes++
	s.last = bytes.Clone(raw)
	return nil
}
func (s *sessionTest) reload() {
	s.t.Helper()
	u, err := restore(s.last, 1)
	if err != nil {
		s.t.Fatal(err)
	}
	s.engine = makeEngine(&repo{u: u}, s.holder, s.commit)
}
func (s *sessionTest) send(method string, in, out proto.Message, want codes.Code) string {
	s.t.Helper()
	name := ""
	for path := range s.api {
		if strings.HasSuffix(path, "."+method) {
			if name != "" {
				s.t.Fatal("ambiguous", method)
			}
			name = path
		}
	}
	if name == "" {
		s.t.Fatal("absent", method)
	}
	b, err := proto.Marshal(in)
	if err != nil {
		s.t.Fatal(err)
	}
	before := store.CloneUserState(s.db.u)
	writes := s.writes
	data, names, err := s.call(name, b)
	if status.Code(err) != want {
		s.t.Fatalf("%s expected %s, got %v", name, want, err)
	}
	if err != nil {
		if s.writes != writes || len(data) > 0 || names != "" || !reflect.DeepEqual(before, s.db.u) {
			for i := 0; i < reflect.TypeOf(before).NumField(); i++ {
				if !reflect.DeepEqual(reflect.ValueOf(before).Field(i).Interface(), reflect.ValueOf(s.db.u).Field(i).Interface()) {
					s.t.Log("field", reflect.TypeOf(before).Field(i).Name)
				}
			}
			s.t.Fatalf("%s mutated state on failure", name)
		}
	} else if out != nil {
		if err := proto.Unmarshal(data, out); err != nil {
			s.t.Fatal(name, err)
		}
	}
	return names
}
func (s *sessionTest) ok(method string, in, out proto.Message) string {
	s.t.Helper()
	return s.send(method, in, out, codes.OK)
}
func TestNXBranchingAndReplay(t *testing.T) {
	s := fixture(t)
	s.send("QuestService/SetRoute", &pb.SetRouteRequest{MainQuestRouteId: 999}, nil, codes.NotFound)
	for _, id := range []int32{1, 2, 3, 2, 4} {
		s.ok("QuestService/SetRoute", &pb.SetRouteRequest{MainQuestRouteId: id}, nil)
		s.reload()
		if s.db.u.MainQuest.CurrentMainQuestRouteId != id || s.db.u.MainQuest.MainQuestSeasonId != map[int32]int32{1: 1, 2: 2, 3: 2, 4: 3}[id] {
			t.Fatal("route or season dropped", id)
		}
	}
	s.send("QuestService/UpdateReplayFlowSceneProgress", &pb.UpdateReplayFlowSceneProgressRequest{QuestSceneId: 44}, nil, codes.NotFound)
	q := &pb.SetQuestSceneChoiceRequest{QuestSceneId: 2, QuestFlowType: 1, ChoiceNumber: 1}
	var reply pb.SetQuestSceneChoiceResponse
	s.ok("QuestService/SetQuestSceneChoice", q, &reply)
	if reply.DiffUserData["IUserQuestSceneChoice"] == nil || reply.DiffUserData["IUserQuestSceneChoiceHistory"] == nil {
		t.Fatal("missing choice diff", reply.String())
	}
	s.reload()
	q.ChoiceNumber = 2
	s.ok("QuestService/SetQuestSceneChoice", q, &reply)
	s.reload()
	if s.db.u.QuestSceneChoices[55].QuestSceneChoiceEffectId != 102 || len(s.db.u.QuestSceneChoiceHistories) != 2 {
		t.Fatal("choice state")
	}
	q.ChoiceNumber = 3
	s.send("QuestService/SetQuestSceneChoice", q, nil, codes.FailedPrecondition)
	s.ok("QuestService/UpdateReplayFlowSceneProgress", &pb.UpdateReplayFlowSceneProgressRequest{QuestSceneId: 4}, nil)
}
func TestNXWaveQuestAndRetry(t *testing.T) {
	s := fixture(t)
	begin := &pb.StartMainQuestRequest{QuestId: 1, IsMainFlow: true}
	s.ok("QuestService/StartMainQuest", begin, nil)
	s.reload()
	starts := s.writes
	s.ok("QuestService/StartMainQuest", begin, nil)
	if s.writes != starts {
		t.Fatal("retried quest start committed twice")
	}
	s.send("BattleService/FinishWave", &pb.FinishWaveRequest{}, nil, codes.FailedPrecondition)
	s.ok("BattleService/StartWave", &pb.StartWaveRequest{}, nil)
	s.reload()
	s.ok("BattleService/StartWave", &pb.StartWaveRequest{}, nil)
	if s.db.u.Battle.StartCount != 1 {
		t.Fatal("retried wave start counted twice")
	}
	finish := &pb.FinishWaveRequest{ElapsedFrameCount: 120, BattleDetail: &pb.BattleDetail{MaxDamage: 960, ComboCount: 7, PlayerWeaponActiveSkillUsedCount: 2, CostumeBattleInfo: []*pb.CostumeBattleInfo{{IsAlive: true, MaxHp: 100, RemainingHp: 65}}}}
	s.ok("BattleService/FinishWave", finish, nil)
	s.reload()
	n := s.writes
	finish.Vt = "retry-token"
	s.ok("BattleService/FinishWave", finish, nil)
	facts := s.db.u.QuestBattle
	if n != s.writes || facts.WaveCount != 1 || facts.MaxDamage != 960 || facts.MinHpPercent != 65 || facts.WeaponSkillUseCount != 2 || s.db.u.Battle.FinishCount != 1 {
		t.Fatal("wave", facts)
	}
	finish.ElapsedFrameCount = -1
	s.send("BattleService/FinishWave", finish, nil, codes.InvalidArgument)
	finish.ElapsedFrameCount = 99
	s.send("BattleService/FinishWave", finish, nil, codes.FailedPrecondition)
	end := &pb.FinishMainQuestRequest{QuestId: 1, IsMainFlow: true}
	before := s.db.u.Gem.FreeGem
	s.fail = true
	s.send("QuestService/FinishMainQuest", end, nil, codes.Internal)
	s.fail = false
	var out, again pb.FinishMainQuestResponse
	names := s.ok("QuestService/FinishMainQuest", end, &out)
	if s.db.u.Quests[1].ClearCount != 1 || s.db.u.Gem.FreeGem != before+10 || len(out.FirstClearReward) == 0 || out.DiffUserData["IUserGem"] == nil || out.DiffUserData["IUserQuest"] == nil {
		t.Fatalf("clear: %d %d %s", before, s.db.u.Gem.FreeGem, out.String())
	}
	s.reload()
	n = s.writes
	if names != s.ok("QuestService/FinishMainQuest", end, &again) || !proto.Equal(&out, &again) || n != s.writes {
		t.Fatal("retry changed result or saved twice")
	}
	s.ok("ShopService/Buy", &pb.BuyRequest{ShopId: 1, ShopItems: map[int32]int32{8: 1}}, nil)
	s.reload()
	s.ok("QuestService/FinishMainQuest", end, &again)
	if len(again.DiffUserData) != 0 || s.db.u.Gem.FreeGem != before+5 || s.db.u.ConsumableItems[23] < 2 {
		t.Fatal("replayed stale diff")
	}
	s.ok("QuestService/StartMainQuest", begin, nil)
	s.ok("QuestService/FinishMainQuest", end, &again)
	if s.db.u.Quests[1].ClearCount != 2 || len(again.FirstClearReward) > 0 {
		t.Fatal("new run was dropped or paid twice")
	}
}
func TestNXExtraAndEvent(t *testing.T) {
	s := fixture(t)
	s.ok("QuestService/StartExtraQuest", &pb.StartExtraQuestRequest{QuestId: 3, UserDeckNumber: 1}, nil)
	s.ok("QuestService/UpdateExtraQuestSceneProgress", &pb.UpdateExtraQuestSceneProgressRequest{QuestSceneId: 7}, nil)
	s.ok("QuestService/FinishExtraQuest", &pb.FinishExtraQuestRequest{QuestId: 3, IsRetired: true}, nil)
	if s.db.u.Quests[3].ClearCount != 0 {
		t.Fatal("retirement counted as clear")
	}
	s.ok("QuestService/StartEventQuest", &pb.StartEventQuestRequest{EventQuestChapterId: 1, QuestId: 4, UserDeckNumber: 1}, nil)
	s.ok("QuestService/UpdateEventQuestSceneProgress", &pb.UpdateEventQuestSceneProgressRequest{QuestSceneId: 9}, nil)
	q := &pb.FinishEventQuestRequest{EventQuestChapterId: 1, QuestId: 4}
	s.ok("QuestService/FinishEventQuest", q, nil)
	s.reload()
	n := s.writes
	s.ok("QuestService/FinishEventQuest", q, nil)
	if s.writes != n || s.db.u.Quests[4].ClearCount != 1 {
		t.Fatal("event retry")
	}
	s.send("QuestService/SkipQuestBulk", &pb.SkipQuestBulkRequest{SkipQuestInfo: []*pb.SkipQuestInfo{{QuestId: 4, SkipCount: 1}, {QuestId: 999, SkipCount: 1}}}, nil, codes.NotFound)
}
func TestNXShopAndInventory(t *testing.T) {
	s := fixture(t)
	s.db.u.Gem.FreeGem = 15
	for _, basket := range []map[int32]int32{{8: 1, 9: 1}, {8: -1}, {8: 2147483647}, {8: 4}} {
		s.send("ShopService/Buy", &pb.BuyRequest{ShopItems: basket}, nil, codes.FailedPrecondition)
	}
	pending := &pb.CreatePurchaseTransactionRequest{ShopId: 1, ShopItemId: 8}
	var a, b pb.CreatePurchaseTransactionResponse
	s.ok("ShopService/CreatePurchaseTransaction", pending, &a)
	s.reload()
	n := s.writes
	s.ok("ShopService/CreatePurchaseTransaction", pending, &b)
	if !proto.Equal(&a, &b) || a.PurchaseTransactionId == "" || s.writes != n || s.db.u.Gem.FreeGem != 10 {
		t.Fatal("pack double charged")
	}
	confirm := &pb.PurchaseGooglePlayStoreProductRequest{PurchaseTransactionId: a.PurchaseTransactionId}
	s.ok("ShopService/PurchaseGooglePlayStoreProduct", confirm, nil)
	s.reload()
	s.ok("ShopService/PurchaseGooglePlayStoreProduct", confirm, nil)
	if s.db.u.Gem.FreeGem != 10 || s.db.u.NXPurchasePending != "" {
		t.Fatal("pack confirmation")
	}
	s.db.u.Weapons["w"] = store.WeaponState{UserWeaponUuid: "w", WeaponId: 901}
	s.holder.Get().Weapon.Weapons[901] = masterdata.EntityMWeapon{WeaponId: 901}
	s.send("WeaponService/Protect", &pb.ProtectRequest{UserWeaponUuid: []string{"w", "absent"}}, nil, codes.NotFound)
	s.ok("WeaponService/Protect", &pb.ProtectRequest{UserWeaponUuid: []string{"w"}}, nil)
	s.reload()
	s.send("WeaponService/Sell", &pb.SellRequest{UserWeaponUuid: []string{"w"}}, nil, codes.FailedPrecondition)
	s.send("WeaponService/EnhanceByMaterial", &pb.EnhanceByMaterialRequest{UserWeaponUuid: "w", Materials: map[int32]int32{1: -1}}, nil, codes.InvalidArgument)
	s.send("CostumeService/Enhance", &pb.EnhanceRequest{UserCostumeUuid: "missing", Materials: map[int32]int32{1: 1}}, nil, codes.FailedPrecondition)
	s.send("WeaponService/EnhanceByWeapon", &pb.EnhanceByWeaponRequest{UserWeaponUuid: "w", MaterialUserWeaponUuids: []string{"w"}}, nil, codes.InvalidArgument)
}
func TestNXDrawLimits(t *testing.T) {
	s := fixture(t)
	s.db.u.Gem.FreeGem = 30
	cat := s.holder.Get()
	cat.GachaEntries = append(cat.GachaEntries, store.GachaCatalogEntry{
		GachaId: 66000111, GachaLabelType: model.GachaLabelChapter, IsUserGachaUnlock: true,
		PricePhases: []store.GachaPricePhaseEntry{{PhaseId: 665599, PriceType: model.PriceTypeGem, Price: 5, DrawCount: 1, LimitExecCount: 1}},
		BoxContents: []store.GachaBoxContent{{PossessionType: 5, PossessionId: 231, Count: 2}}})
	req := &pb.DrawRequest{GachaId: 66000111, GachaPricePhaseId: 777, ExecCount: 1}
	s.send("GachaService/Draw", req, nil, codes.FailedPrecondition)
	req.GachaPricePhaseId = 665599
	var out pb.DrawResponse
	s.ok("GachaService/Draw", req, &out)
	s.reload()
	if len(out.GachaResult) != 1 || s.db.u.Materials[231] == 0 || s.db.u.Gem.FreeGem != 25 || out.DiffUserData["IUserMaterial"] == nil {
		t.Fatal("draw", out.String())
	}
	s.send("GachaService/Draw", req, nil, codes.FailedPrecondition)
}

func TestNXLegacyRoundTrip(t *testing.T) {
	path := os.Getenv("REIN_TEST_RC1")
	if path == "" {
		t.Skip("requires rc1 test/compat/legacy.go output")
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	s := fixture(t)
	for i := 0; i < 2; i++ {
		u, err := restore(raw, 1)
		if err != nil {
			t.Fatal(err)
		}
		prepareProfile(&u, s.holder, 1800000000000)
		if u.Profile.Name != "Тест" || u.MainQuest.CurrentMainQuestRouteId != 3 || u.Quests[2].ClearCount != 7 || u.Materials[23] != 12 || u.NXPurchasePending != "local-test" || u.Weapons["test"].Level != 29 || !u.Weapons["test"].IsProtected {
			t.Fatalf("profile changed on pass %d", i)
		}
		if u.QuestSceneChoices[55].QuestSceneChoiceEffectId != 101 || u.QuestSceneChoiceHistories[101].ChoiceDatetime != 1700000000123 || u.CostumeLevelBonusSeenLevels[445] != 40 || u.Ext.LevelBonusKept[445] != 3 || u.Ext.BoxMonth[123] == 0 || u.DailyGroupReward.LastRewardReceiveEventQuestDailyGroupId != 101 {
			t.Fatalf("lost progression on pass %d", i)
		}
		if u.Ext.Pvp.OpponentDecks[15] != 1234 || u.Ext.Pvp.SeasonResult.FinalPoint != 300 || u.BeginnerCampaign.BeginnerCampaignId != 37 || u.ComebackCampaign.ComebackCampaignId != 79 {
			t.Fatal("lost season or campaign")
		}
		if u.ConsumableItems[1205] != 3 || u.ConsumableItems[1210] != 0 || u.Decks[store.DeckKey{DeckType: 1, UserDeckNumber: 1}].UserDeckCharacterUuid01 != "oldSlot" {
			t.Fatal("sign-in repairs")
		}
		raw, err = saveBytes(&u)
		if err != nil {
			t.Fatal(err)
		}
	}
}

func TestNXPortalAndGift(t *testing.T) {
	s := fixture(t)
	s.db.u.PortalCageStatus.DropItemStartDatetime = 1700000000000
	fruit := s.holder.Get().PortalCageFruit
	fruit.Drops = []masterdata.FruitDrop{{PossessionType: model.PossessionTypeMaterial, PossessionId: 991, Count: 1}}
	var drops pb.GetDropItemResponse
	s.ok("PortalCageService/GetDropItem", nil, &drops)
	if len(drops.PortalCageDropItem) != 3 || s.db.u.Materials[991] != 3 || drops.DiffUserData["IUserMaterial"] == nil {
		t.Fatalf("room reward %v", drops.String())
	}
	s.reload()
	s.ok("PortalCageService/GetDropItem", nil, &drops)
	if len(drops.PortalCageDropItem) != 0 || s.db.u.Materials[991] != 3 {
		t.Fatal("fruit duplicated")
	}
	s.db.u.Gifts.NotReceived = []store.NotReceivedGiftState{{UserGiftUuid: "one", GiftCommon: store.GiftCommonState{PossessionType: 5, PossessionId: 991, Count: 4, GrantDatetime: 1700000000000}}}
	req := &pb.ReceiveGiftRequest{UserGiftUuid: []string{"one", "one"}}
	var gift pb.ReceiveGiftResponse
	s.ok("GiftService/ReceiveGift", req, &gift)
	if len(gift.ReceivedGiftUuid) != 1 || s.db.u.Materials[991] != 7 || gift.DiffUserData["IUserMaterial"] == nil {
		t.Fatalf("gift %v", gift.String())
	}
	s.reload()
	s.ok("GiftService/ReceiveGift", req, &gift)
	if len(gift.ReceivedGiftUuid) != 0 || s.db.u.Materials[991] != 7 {
		t.Fatal("gift duplicated after reload")
	}
}

func TestNXSequenceOnce(t *testing.T) {
	s := fixture(t)
	req := &pb.UpdateSequenceRequest{GimmickSequenceScheduleId: 7, GimmickSequenceId: 11}
	var reply pb.UpdateSequenceResponse
	s.ok("GimmickService/UpdateSequence", req, &reply)
	if reply.DiffUserData["IUserGimmickSequence"] == nil {
		t.Fatal("missing sequence delta")
	}
	s.reload()
	n := s.writes
	s.ok("GimmickService/UpdateSequence", req, &reply)
	if len(reply.DiffUserData) != 0 || n != s.writes {
		t.Fatal("duplicate sequence write")
	}
	req.GimmickSequenceId = 0
	s.send("GimmickService/UpdateSequence", req, nil, codes.InvalidArgument)
}

func TestNXSideStoryRun(t *testing.T) {
	s := fixture(t)
	move := "SideStoryQuestService/MoveSideStoryQuestProgress"
	scene := "SideStoryQuestService/UpdateSideStoryQuestSceneProgress"
	reset := "QuestService/ResetLimitContentQuestProgress"
	r := &pb.MoveSideStoryQuestRequest{SideStoryQuestId: 2}
	s.send(move, &pb.MoveSideStoryQuestRequest{SideStoryQuestId: 100}, nil, codes.NotFound)
	var first pb.MoveSideStoryQuestResponse
	s.ok(move, r, &first)
	if s.db.u.SideStoryActiveProgress.CurrentSideStoryQuestSceneId != 4 || len(first.DiffUserData) == 0 {
		t.Fatal("missing intro or diff", first.String())
	}
	s.send(scene, &pb.UpdateSideStoryQuestSceneProgressRequest{SideStoryQuestId: 2, SideStoryQuestSceneId: 654}, nil, codes.InvalidArgument)
	step := &pb.UpdateSideStoryQuestSceneProgressRequest{SideStoryQuestId: 2, SideStoryQuestSceneId: 5}
	s.ok(scene, step, nil)
	s.reload()
	n := s.writes
	s.ok(scene, step, nil)
	if s.writes != n {
		t.Fatal("duplicate scene commit")
	}
	s.ok("QuestService/StartEventQuest", &pb.StartEventQuestRequest{EventQuestChapterId: 1, QuestId: 4, UserDeckNumber: 1}, nil)
	s.ok("QuestService/FinishEventQuest", &pb.FinishEventQuestRequest{EventQuestChapterId: 1, QuestId: 4}, nil)
	s.reload()
	s.ok(move, r, nil)
	if s.db.u.SideStoryActiveProgress.CurrentSideStoryQuestSceneId != 8 || s.db.u.SideStoryQuests[2].SideStoryQuestStateType != model.SideStoryQuestStateCleared {
		t.Fatal("missing side story conclusion")
	}
	s.send(reset, &pb.ResetLimitContentQuestProgressRequest{EventQuestChapterId: 100, QuestId: 4}, nil, codes.InvalidArgument)
	s.ok(reset, &pb.ResetLimitContentQuestProgressRequest{EventQuestChapterId: 1, QuestId: 4}, nil)
	s.reload()
	if s.db.u.SideStoryActiveProgress.CurrentSideStoryQuestId != 0 || s.db.u.SideStoryQuests[2].HeadSideStoryQuestSceneId != 0 || s.db.u.QuestLimitContentStatus[4].LimitContentQuestStatusType != 0 || s.db.u.Quests[4].ClearCount != 1 {
		t.Fatal("wrong reset scope")
	}
	s.ok(move, r, nil)
	if s.db.u.SideStoryActiveProgress.CurrentSideStoryQuestSceneId != 4 {
		t.Fatal("did not return to intro")
	}
}

func TestNXUpgradesAndGold(t *testing.T) {
	s := fixture(t)
	c := s.holder.Get()
	cfg := c.GameConfig
	cfg.WeaponLimitBreakAvailableCount = 2
	cfg.CostumeLimitBreakAvailableCount = 1
	gold := cfg.ConsumableItemIdForGold
	cost := masterdata.NumericalFunc{Type: model.NumericalFunctionTypeLinear, Params: []int32{3, 0}}
	c.Weapon.Weapons[901] = masterdata.EntityMWeapon{WeaponId: 901, WeaponSpecificEnhanceId: 12, WeaponSpecificLimitBreakMaterialGroupId: 21}
	c.Weapon.LimitBreakMaterialsByGroup[21] = []masterdata.EntityMWeaponSpecificLimitBreakMaterialGroup{{MaterialId: 33, Count: 10}}
	c.Costume.Costumes[902] = masterdata.EntityMCostume{CostumeId: 902, CostumeLimitBreakMaterialGroupId: 24, RarityType: 3, CharacterId: 50}
	c.Costume.LimitBreakMaterialsByGroup[24] = []masterdata.EntityMCostumeLimitBreakMaterialGroup{{MaterialId: 34, Count: 5}, {MaterialId: 35, Count: 5}}
	c.Costume.LimitBreakCostByRarity[3] = cost
	c.CharacterRebirth.StepGroupByCharacterId[50] = 64
	cfg.CharacterRebirthConsumeGold = 4
	for i := int32(0); i < 2; i++ {
		c.CharacterRebirth.StepByGroupAndCount[masterdata.StepKey{GroupId: 64, BeforeRebirthCount: i}] = masterdata.EntityMCharacterRebirthStepGroup{CharacterRebirthMaterialGroupId: 31}
	}
	c.CharacterRebirth.MaterialsByGroupId[31] = []masterdata.EntityMCharacterRebirthMaterialGroup{{MaterialId: 36, Count: 2}}
	u := &s.db.u
	u.Weapons["w"] = store.WeaponState{UserWeaponUuid: "w", WeaponId: 901, Level: 1}
	u.Costumes["c"] = store.CostumeState{UserCostumeUuid: "c", CostumeId: 902, Level: 1}
	u.Materials[33], u.Materials[34], u.Materials[35], u.Materials[36] = 40, 15, 12, 4
	u.ConsumableItems[gold] = 59
	w := "WeaponService/LimitBreakByMaterial"
	weapon := &pb.LimitBreakByMaterialRequest{UserWeaponUuid: "w", Materials: map[int32]int32{33: 20}}
	s.send(w, weapon, nil, codes.FailedPrecondition)
	// A missing master price must never result in a free upgrade.
	c.Weapon.LimitBreakCostByMaterialByEnhanceId[12] = cost
	s.send(w, weapon, nil, codes.FailedPrecondition)
	raw, _ := proto.Marshal(weapon)
	_, _, err := s.call("/apb.api.weapon.WeaponService/LimitBreakByMaterial", raw)
	if f, ok := err.(*clientFault); !ok || f.fields != "1,900000,900000" || status.Code(err) != codes.FailedPrecondition {
		t.Fatalf("missing client error: %#v", err)
	}
	u.ConsumableItems[gold] = 90
	weapon.Materials[33] = 19
	s.send(w, weapon, nil, codes.FailedPrecondition)
	weapon.Materials[33] = 20
	var wr pb.LimitBreakByMaterialResponse
	s.ok(w, weapon, &wr)
	if len(wr.DiffUserData) == 0 || u.Weapons["w"].LimitBreakCount != 2 || u.Materials[33] != 20 || u.ConsumableItems[gold] != 30 {
		t.Fatal("multi-step weapon upgrade", wr.String())
	}
	s.send(w, weapon, nil, codes.FailedPrecondition)
	s.send("WeaponService/Evolve", &pb.EvolveRequest{UserWeaponUuid: "w"}, nil, codes.FailedPrecondition)
	costume := &pb.LimitBreakRequest{UserCostumeUuid: "c", Materials: map[int32]int32{34: 2, 35: 3}}
	slot := "CostumeService/LimitBreak"
	s.send(slot, costume, nil, codes.FailedPrecondition)
	costume.Materials = map[int32]int32{34: 5}
	s.ok(slot, costume, nil)
	s.send(slot, costume, nil, codes.FailedPrecondition)
	s.reload()
	u = &s.db.u
	if u.Costumes["c"].LimitBreakCount != 1 || u.Materials[34] != 10 || u.Materials[35] != 12 || u.ConsumableItems[gold] != 15 {
		t.Fatal("costume payment")
	}
	r := &pb.RebirthRequest{CharacterId: 50, RebirthCount: 3}
	s.send("CharacterService/Rebirth", r, nil, codes.FailedPrecondition)
	r.RebirthCount = 2
	s.ok("CharacterService/Rebirth", r, nil)
	s.reload()
	u = &s.db.u
	if u.CharacterRebirths[50].RebirthCount != 2 || u.Materials[36] != 0 || u.ConsumableItems[gold] != 7 {
		t.Fatal("rebirth payment")
	}
}

func TestNXArenaRestart(t *testing.T) {
	s := fixture(t)
	pool := s.holder.Get().GachaPool
	for i := int32(1); i <= 6; i++ {
		pool.CostumeById[100+i] = masterdata.GachaPoolItem{PossessionId: 100 + i, CharacterId: i, RarityType: model.RaritySSRare}
		pool.WeaponById[200+i] = masterdata.GachaPoolItem{PossessionId: 200 + i, RarityType: model.RaritySSRare}
		pool.CostumeWeaponMap[100+i] = 200 + i
	}
	var list pb.GetMatchingListResponse
	s.ok("PvpService/GetMatchingList", nil, &list)
	if len(list.Matching) < 2 {
		t.Fatal("no local opponents")
	}
	id := list.Matching[0].PlayerId
	start, finish := "PvpService/StartBattle", "PvpService/FinishBattle"
	begin := &pb.StartBattleRequest{OpponentPlayerId: id, UseDeckNumber: 1}
	done := &pb.FinishBattleRequest{OpponentPlayerId: id, IsVictory: true}
	s.send(finish, done, nil, codes.FailedPrecondition)
	s.send(start, &pb.StartBattleRequest{OpponentPlayerId: -1}, nil, codes.NotFound)
	points := s.db.u.Ext.Pvp.BattlePointMilli
	s.db.u.Ext.Pvp.BattlePointMilli = 0
	s.send(start, begin, nil, codes.FailedPrecondition)
	s.db.u.Ext.Pvp.BattlePointMilli = points
	var deck pb.StartBattleResponse
	s.ok(start, begin, &deck)
	if len(deck.OpponentDeckCharacter) != 3 || s.db.u.Ext.Pvp.BattlePointMilli >= points {
		t.Fatal("missing opponent or no cost")
	}
	s.reload()
	n := s.writes
	s.ok(start, begin, nil)
	if s.writes != n {
		t.Fatal("retry spent points again")
	}
	s.send(finish, &pb.FinishBattleRequest{OpponentPlayerId: list.Matching[1].PlayerId}, nil, codes.FailedPrecondition)
	var a, b pb.FinishBattleResponse
	s.ok(finish, done, &a)
	n = s.writes
	s.reload()
	s.ok(finish, done, &b)
	if !proto.Equal(&a, &b) || s.writes != n || s.db.u.Ext.Pvp.Opponent != 0 || len(s.db.u.Ext.Pvp.AttackLog) != 1 {
		t.Fatal("wrong battle history on replay")
	}
}

func TestNXExploreAndOrnament(t *testing.T) {
	s := fixture(t)
	s.holder.Get().GameConfig.ConsumableItemIdForExploreTicket = 81
	s.db.u.ConsumableItems[81] = 1
	begin := &pb.StartExploreRequest{ExploreId: 3, UseConsumableItemId: 81}
	start, finish := "ExploreService/StartExplore", "ExploreService/FinishExplore"
	s.send(start, &pb.StartExploreRequest{ExploreId: 3, UseConsumableItemId: 51}, nil, codes.InvalidArgument)
	s.ok(start, begin, nil)
	s.reload()
	s.ok(start, begin, nil)
	if s.db.u.ConsumableItems[81] != 0 || s.db.u.Explore.PlayingExploreId != 3 {
		t.Fatal("exploration admission")
	}
	s.send(finish, &pb.FinishExploreRequest{ExploreId: 3, Score: -1}, nil, codes.InvalidArgument)
	done := &pb.FinishExploreRequest{ExploreId: 3, Score: 100}
	var a, b pb.FinishExploreResponse
	s.ok(finish, done, &a)
	n := s.writes
	s.reload()
	s.ok(finish, done, &b)
	if s.writes != n || !proto.Equal(&a, &b) || a.AcquireStaminaCount <= 0 || s.db.u.ExploreScores[3].MaxScore != 100 {
		t.Fatal("exploration reward")
	}
	s.send(start, begin, nil, codes.FailedPrecondition)
	gems := s.db.u.Gem.FreeGem
	s.ok("CageOrnamentService/RecordAccess", &pb.RecordAccessRequest{CageOrnamentId: 16}, nil)
	req := &pb.ReceiveRewardRequest{CageOrnamentId: 16}
	var reward pb.ReceiveRewardResponse
	s.ok("CageOrnamentService/ReceiveReward", req, &reward)
	if len(reward.CageOrnamentReward) != 1 || s.db.u.Gem.FreeGem != gems+5 {
		t.Fatal("ornament reward")
	}
	s.reload()
	s.ok("CageOrnamentService/ReceiveReward", req, &reward)
	if len(reward.CageOrnamentReward) != 0 || s.db.u.Gem.FreeGem != gems+5 {
		t.Fatal("ornament granted twice")
	}
}

func TestNXGachaResetAndDaily(t *testing.T) {
	s := fixture(t)
	cat := s.holder.Get()
	cat.GachaEntries = append(cat.GachaEntries, store.GachaCatalogEntry{
		GachaId: 66000111, GachaLabelType: model.GachaLabelChapter, IsUserGachaUnlock: true,
		PricePhases: []store.GachaPricePhaseEntry{{PhaseId: 665599, PriceType: model.PriceTypeGem, Price: 5, DrawCount: 1}},
		BoxContents: []store.GachaBoxContent{{PossessionType: 5, PossessionId: 231, Count: 1, IsTarget: true}}})
	reset := "GachaService/ResetBoxGacha"
	req := &pb.ResetBoxGachaRequest{GachaId: 66000111}
	s.send(reset, req, nil, codes.FailedPrecondition)
	s.db.u.Gem.FreeGem = 10
	s.ok("GachaService/Draw", &pb.DrawRequest{GachaId: 66000111, GachaPricePhaseId: 665599, ExecCount: 1}, nil)
	s.reload()
	s.ok(reset, req, nil)
	if s.db.u.Gacha.BannerStates[66000111].BoxNumber != 2 {
		t.Fatal("box not replenished")
	}
	s.send(reset, req, nil, codes.FailedPrecondition)
	cat.GachaHandler.Config.RewardGachaDailyMaxCount = 1
	var spin pb.RewardDrawResponse
	s.ok("GachaService/RewardDraw", &pb.RewardDrawRequest{}, &spin)
	s.reload()
	if len(spin.RewardGachaResult) != 1 || s.db.u.Gem.FreeGem != 5+spin.RewardGachaResult[0].Count {
		t.Fatal("incorrect daily gems")
	}
	s.send("GachaService/RewardDraw", &pb.RewardDrawRequest{}, nil, codes.FailedPrecondition)
}

func TestNXMissionGrantOnce(t *testing.T) {
	s := fixture(t)
	cat := missions.Current()
	if cat == nil {
		t.Fatal("missing mission holder")
	}
	cat.ById[888] = &missions.Mission{EntityMMission: masterdata.EntityMMission{MissionId: 888, MissionRewardId: 999}}
	cat.Rewards[999] = []masterdata.EntityMMissionReward{{PossessionType: 12, Count: 12}}
	s.db.u.Missions[888] = store.UserMissionState{MissionId: 888, ProgressValue: 1, MissionProgressStatusType: missions.StatusClear}
	before := s.db.u.Gem.FreeGem
	method := "MissionService/ReceiveMissionRewardsById"
	req := &pb.ReceiveMissionRewardsByIdRequest{MissionId: []int32{888, 9999}}
	s.send(method, req, nil, codes.NotFound)
	req.MissionId[1] = 888
	var reply pb.ReceiveMissionRewardsResponse
	s.fail = true
	s.send(method, req, nil, codes.Internal)
	s.fail = false
	s.ok(method, req, &reply)
	if len(reply.ReceivedPossession) != 1 || s.db.u.Gem.FreeGem != before+12 || len(reply.DiffUserData) == 0 {
		t.Fatal("mission payout", reply.String())
	}
	s.reload()
	s.ok(method, req, &reply)
	if len(reply.ReceivedPossession) != 0 || s.db.u.Gem.FreeGem != before+12 || s.db.u.Missions[888].MissionProgressStatusType != missions.StatusRewardReceived {
		t.Fatal("mission duplicated across reload")
	}
}
func TestNXFriendsAcrossBoot(t *testing.T) {
	s := fixture(t)
	var list pb.GetMatchingListResponse
	s.ok("PvpService/GetMatchingList", nil, &list)
	id := list.Matching[0].PlayerId
	s.send("FriendService/SendFriendRequest", &pb.SendFriendRequestRequest{PlayerId: 42}, nil, codes.NotFound)
	s.ok("FriendService/SendFriendRequest", &pb.SendFriendRequestRequest{PlayerId: id}, nil)
	s.ok("FriendService/CheerFriend", &pb.CheerFriendRequest{PlayerId: id}, nil)
	s.ok("FriendService/ReceiveCheer", &pb.ReceiveCheerRequest{PlayerId: id}, nil)
	s.reload()
	stamina := s.db.u.Status.StaminaMilliValue
	s.ok("FriendService/CheerFriend", &pb.CheerFriendRequest{PlayerId: id}, nil)
	s.ok("FriendService/ReceiveCheer", &pb.ReceiveCheerRequest{PlayerId: id}, nil)
	var friends pb.GetFriendListResponse
	s.ok("FriendService/GetFriendList", nil, &friends)
	if len(friends.FriendUser) != 1 || friends.SendCheerCount != 1 || friends.ReceivedCheerCount != 1 || stamina != s.db.u.Status.StaminaMilliValue {
		t.Fatal("support duplicated or lost", friends.String())
	}
}
