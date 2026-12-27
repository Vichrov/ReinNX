package service

import (
	"testing"
	"time"

	"lunar-tear/server/internal/campaign"
)

func TestGreatSuccess(t *testing.T) {
	if !greatSuccessRoll(campaign.RateBonus{}, 199) || greatSuccessRoll(campaign.RateBonus{}, 200) || greatSuccessExpMultiplier != 2 {
		t.Fatal("wrong great success threshold")
	}
}
func TestGreatSuccessCampaign(t *testing.T) {
	cat := loadMaster(t).Get()
	f := campaign.Filter{NowMillis: time.Date(2021, 9, 1, 0, 0, 0, 0, time.UTC).UnixMilli()}
	if got := cat.Campaign.CostumeGreatSuccessBonus(campaign.CostumeTarget{CostumeId: 10100}, f).Apply(greatSuccessBaseRatePermil); got != 360 {
		t.Fatalf("character rate during campaign = %d‰, want 360", got)
	}
	if got := cat.Campaign.WeaponGreatSuccessBonus(campaign.WeaponTarget{WeaponId: 101001}, f).Apply(greatSuccessBaseRatePermil); got != 360 {
		t.Fatalf("weapon rate during campaign = %d‰, want 360", got)
	}
}
