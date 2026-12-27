package service

import (
	"lunar-tear/server/internal/model"
	"strings"
	"testing"

	"lunar-tear/server/internal/campaign"
	"lunar-tear/server/internal/store"
	"lunar-tear/server/internal/userdata"
)

func TestBeginnerAndComebackCampaigns(t *testing.T) {
	h, users := harness(t)
	cat := h.Get().Campaign
	u := &users.user
	const day = int64(86400000)
	now := int64(1_800_000_000_000)

	// A player who started recently becomes a beginner once quest 1 is cleared, for 7 days.
	u.RegisterDatetime = now - day
	cat.RegisterBeginner(u, 0, now)
	if u.BeginnerCampaign.BeginnerCampaignId != 0 {
		t.Fatal("beginner before clearing the unlock quest")
	}
	u.Quests[1] = store.UserQuestState{QuestId: 1, ClearCount: 1, QuestStateType: model.UserQuestStateTypeCleared}
	cat.RegisterBeginner(u, 1, now)
	if cat.FilterFor(u, now+6*day).StatusSince[campaign.TargetUserStatusBeginner] == 0 || cat.FilterFor(u, now+8*day).StatusSince[campaign.TargetUserStatusBeginner] != 0 {
		t.Fatalf("beginner status: %+v", u.BeginnerCampaign)
	}
	if rows := userdata.ProjectTables(*u, []string{"IUserBeginnerCampaign"})["IUserBeginnerCampaign"]; !strings.Contains(rows, `"beginnerCampaignId":1`) {
		t.Fatalf("IUserBeginnerCampaign: %s", rows)
	}

	// Back after 40 days away: a comeback player for the campaign's term.
	later := now + 60*day
	u.Login.LastLoginDatetime = later - 40*day
	cat.RegisterComeback(u, later)
	if u.ComebackCampaign.ComebackCampaignId == 0 || cat.FilterFor(u, later+day).StatusSince[campaign.TargetUserStatusComeback] == 0 {
		t.Fatalf("comeback: %+v", u.ComebackCampaign)
	}
	// A short break is not a comeback.
	v := newMemUsers().user
	v.Quests[1] = store.UserQuestState{QuestId: 1, ClearCount: 1, QuestStateType: model.UserQuestStateTypeCleared}
	v.Login.LastLoginDatetime = later - 3*day
	cat.RegisterComeback(&v, later)
	if v.ComebackCampaign.ComebackCampaignId != 0 {
		t.Fatal("comeback after 3 days")
	}
}
