package main

import (
	"bytes"
	"encoding/gob"
	"encoding/json"
	"fmt"
	"google.golang.org/protobuf/proto"
	pb "lunar-tear/server/gen/proto"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/store"
	"time"
)

// Owned by the serial h2 event loop. Account setup and session validation remain
// with OnePlayer. Only the authenticated, process-local key is valid here.
type repo struct {
	u     store.UserState
	dirty bool
}

func (r *repo) ResolveUserId(key string) (int64, error) {
	if key != "local" {
		return 0, store.ErrNotFound
	}
	return r.u.UserId, nil
}
func (r *repo) DefaultUserId() (int64, error) { return r.u.UserId, nil }
func (r *repo) GetUserByUUID(k string) (int64, error) {
	if k != r.u.Uuid {
		return 0, store.ErrNotFound
	}
	return r.DefaultUserId()
}
func (r *repo) LoadUser(id int64) (store.UserState, error) {
	if id != r.u.UserId {
		return store.UserState{}, store.ErrNotFound
	}
	return store.CloneUserState(r.u), nil
}
func (r *repo) UpdateUser(id int64, fn func(*store.UserState)) (store.UserState, error) {
	u, e := r.LoadUser(id)
	if e != nil {
		return u, e
	}
	store.UpgradeTimeKeys(&u, gametime.NowMillis())
	u.EnsureMaps()
	fn(&u)
	store.LinkQuests(&u)
	r.u = u
	r.dirty = true
	return r.LoadUser(id)
}
func (r *repo) GetFacebookId(id int64) (int64, error)       { return 0, store.ErrNotFound }
func (r *repo) GetUserByFacebookId(id int64) (int64, error) { return 0, store.ErrNotFound }
func (r *repo) SetFacebookId(id, fb int64) error            { return store.ErrNotFound }
func (r *repo) ClearFacebookId(id int64) error              { return store.ErrNotFound }
func (r *repo) UpdateUUID(id int64, u string) error         { return store.ErrNotFound }
func (r *repo) CreateUser(k string, p model.ClientPlatform) (int64, error) {
	return 0, store.ErrNotFound
}
func (r *repo) CreateSession(k string, d time.Duration) (store.SessionState, error) {
	return store.SessionState{}, store.ErrNotFound
}
func saveBytes(u *store.UserState) ([]byte, error) {
	var b bytes.Buffer
	err := gob.NewEncoder(&b).Encode(u)
	return b.Bytes(), err
}
func restore(b []byte, id int64) (store.UserState, error) {
	var u store.UserState
	if err := gob.NewDecoder(bytes.NewReader(b)).Decode(&u); err != nil {
		return u, err
	}
	if id <= 0 || u.UserId != id {
		return u, fmt.Errorf("saved player mismatch")
	}
	u.EnsureMaps()
	return u, nil
}

type tables map[string]string

func each[T any](t tables, key string, fn func(T)) error {
	raw := t[key]
	if raw == "" || raw == "[]" {
		return nil
	}
	var a []T
	if err := json.Unmarshal([]byte(raw), &a); err != nil {
		return fmt.Errorf("%s: %w", key, err)
	}
	for _, v := range a {
		fn(v)
	}
	return nil
}

// The only mutable records of 0.4.18 were the profile, story and sequences.
// Use the old DataService's projection so its save overlays are applied once.
func migrate(b []byte, id int64) (store.UserState, error) {
	u := store.SeedUserState(id, "nx-local", gametime.NowMillis(), model.DefaultPlatform)
	u.EnsureMaps()
	var data pb.UserDataGetResponse
	if err := proto.Unmarshal(b, &data); err != nil {
		return *u, err
	}
	t := tables(data.UserDataJson)
	var ident struct{ UserId, RegisterDatetime, GameStartDatetime, LatestVersion int64 }
	type item struct{ MaterialId, ImportantItemId, ConsumableItemId, Count int32 }
	type seq struct {
		GimmickSequenceScheduleId, GimmickSequenceId int32
		IsGimmickSequenceCleared                     bool
		ClearDatetime, LatestVersion                 int64
	}
	for _, err := range []error{
		each(t, "IUser", func(v struct{ UserId, RegisterDatetime, GameStartDatetime, LatestVersion int64 }) { ident = v }),
		each(t, "IUserProfile", func(v store.UserProfileState) { u.Profile = v }),
		each(t, "IUserStatus", func(v store.UserStatusState) { u.Status = v }),
		each(t, "IUserSetting", func(v store.UserSettingState) { u.Setting = v }),
		each(t, "IUserGem", func(v store.UserGemState) { u.Gem = v }),
		each(t, "IUserLogin", func(v store.UserLoginState) { u.Login = v }),
		each(t, "IUserLoginBonus", func(v store.UserLoginBonusState) { u.LoginBonus = v }),
		each(t, "IUserShopReplaceable", func(v store.UserShopReplaceableState) { u.ShopReplaceable = v }),
		each(t, "IUserShopReplaceableLineup", func(v store.UserShopReplaceableLineupState) { u.ShopReplaceableLineup[v.SlotNumber] = v }),
		each(t, "IUserShopItem", func(v store.UserShopItemState) { u.ShopItems[v.ShopItemId] = v }),
		each(t, "IUserQuestMission", func(v store.UserQuestMissionState) {
			u.QuestMissions[store.QuestMissionKey{QuestId: v.QuestId, QuestMissionId: v.QuestMissionId}] = v
		}),
		each(t, "IUserQuest", func(v store.UserQuestState) { u.Quests[v.QuestId] = v }),
		each(t, "ReinLegacyDeck", func(v store.UserQuestState) {
			q, ok := u.Quests[v.QuestId]
			if ok && v.UserDeckNumber > 0 {
				q.UserDeckNumber = v.UserDeckNumber
				u.Quests[v.QuestId] = q
			}
		}),
		each(t, "IUserTutorialProgress", func(v store.TutorialProgressState) { u.Tutorials[v.TutorialType] = v }),
		each(t, "IUserMission", func(v store.UserMissionState) { u.Missions[v.MissionId] = v }),
		each(t, "IUserCharacter", func(v store.CharacterState) { u.Characters[v.CharacterId] = v }),
		each(t, "IUserCostume", func(v store.CostumeState) { u.Costumes[v.UserCostumeUuid] = v }),
		each(t, "IUserCostumeActiveSkill", func(v store.CostumeActiveSkillState) { u.CostumeActiveSkills[v.UserCostumeUuid] = v }),
		each(t, "IUserWeaponNote", func(v store.WeaponNoteState) { u.WeaponNotes[v.WeaponId] = v }),
		each(t, "IUserWeapon", func(v store.WeaponState) { u.Weapons[v.UserWeaponUuid] = v }),
		each(t, "IUserCompanion", func(v store.CompanionState) { u.Companions[v.UserCompanionUuid] = v }),
		each(t, "IUserDeckCharacter", func(v store.DeckCharacterState) { u.DeckCharacters[v.UserDeckCharacterUuid] = v }),
		each(t, "IUserDeck", func(v store.DeckState) {
			u.Decks[store.DeckKey{DeckType: v.DeckType, UserDeckNumber: v.UserDeckNumber}] = v
		}),
		each(t, "IUserWeaponSkill", func(v store.WeaponSkillState) {
			u.WeaponSkills[v.UserWeaponUuid] = append(u.WeaponSkills[v.UserWeaponUuid], v)
		}),
		each(t, "IUserWeaponAbility", func(v store.WeaponAbilityState) {
			u.WeaponAbilities[v.UserWeaponUuid] = append(u.WeaponAbilities[v.UserWeaponUuid], v)
		}),
		each(t, "IUserConsumableItem", func(v item) { u.ConsumableItems[v.ConsumableItemId] = v.Count }),
		each(t, "IUserMaterial", func(v item) { u.Materials[v.MaterialId] = v.Count }),
		each(t, "IUserImportantItem", func(v item) { u.ImportantItems[v.ImportantItemId] = v.Count }),
		each(t, "IUserMainQuestMainFlowStatus", func(v store.MainQuestState) {
			q := &u.MainQuest
			q.CurrentQuestSceneId = v.CurrentQuestSceneId
			q.HeadQuestSceneId = v.HeadQuestSceneId
			q.CurrentMainQuestRouteId = v.CurrentMainQuestRouteId
			q.IsReachedLastQuestScene = v.IsReachedLastQuestScene
			q.LatestVersion = v.LatestVersion
		}),
		each(t, "IUserMainQuestFlowStatus", func(v store.MainQuestState) { u.MainQuest.CurrentQuestFlowType = v.CurrentQuestFlowType }),
		each(t, "IUserMainQuestProgressStatus", func(v store.MainQuestState) {
			q := &u.MainQuest
			q.ProgressQuestSceneId = v.CurrentQuestSceneId
			q.ProgressHeadQuestSceneId = v.HeadQuestSceneId
			q.ProgressQuestFlowType = v.CurrentQuestFlowType
		}),
		each(t, "IUserGimmickSequence", func(v seq) {
			k := store.GimmickSequenceKey{GimmickSequenceScheduleId: v.GimmickSequenceScheduleId, GimmickSequenceId: v.GimmickSequenceId}
			u.Gimmick.Sequences[k] = store.GimmickSequenceState{Key: k, IsGimmickSequenceCleared: v.IsGimmickSequenceCleared, ClearDatetime: v.ClearDatetime, LatestVersion: v.LatestVersion}
		}),
	} {
		if err != nil {
			return *u, err
		}
	}
	if ident.UserId != id || id <= 0 {
		return *u, fmt.Errorf("legacy id mismatch")
	}
	if ident.RegisterDatetime > 0 {
		u.RegisterDatetime = ident.RegisterDatetime
	}
	if ident.GameStartDatetime > 0 {
		u.GameStartDatetime = ident.GameStartDatetime
	}
	u.LatestVersion = ident.LatestVersion
	return *u, nil
}

// Bunker fast path for dozens of UpdateSequence calls during a scene change.
// Preserve the previous map until a successful commit for crash rollback.
func (r *repo) EnsureGimmickSequence(id int64, schedule, sequence int32, maxRows int) (bool, bool, error) {
	if id != r.u.UserId {
		return false, false, store.ErrNotFound
	}
	k := store.GimmickSequenceKey{GimmickSequenceScheduleId: schedule, GimmickSequenceId: sequence}
	old := r.u.Gimmick.Sequences
	if _, ok := old[k]; ok {
		return false, true, nil
	}
	if len(old) >= maxRows {
		return false, false, nil
	}
	next := make(map[store.GimmickSequenceKey]store.GimmickSequenceState, len(old)+1)
	for key, v := range old {
		next[key] = v
	}
	next[k] = store.GimmickSequenceState{Key: k}
	r.u.Gimmick.Sequences = next
	r.dirty = true
	return true, true, nil
}
