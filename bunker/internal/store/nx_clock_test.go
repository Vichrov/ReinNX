package store

import (
	"lunar-tear/server/internal/gametime"
	"testing"
)

func TestNXFutureTimeRecovery(t *testing.T) {
	const now int64 = 1780000000000
	const day int64 = 86400000
	var u UserState
	p := &u.Ext.Pvp
	u.Status.StaminaMilliValue = 30000
	u.Status.StaminaUpdateDatetime = now + day
	p.BattlePointUpdated = now + day
	p.BattlePointMilli = 24000
	p.WinStreakUpdated = now - day
	last := gametime.WeeklyVersion(now - 7*day)
	next := gametime.WeeklyVersion(now + 7*day)
	unpaid := gametime.WeeklyVersion(now + 14*day)
	p.RewardWeekVersion = next
	p.Weekly = []PvpWeeklyResult{{WeekVersion: last}, {WeekVersion: next}, {WeekVersion: unpaid}}
	bird := GimmickOrnamentKey{GimmickId: 11011001}
	pile := GimmickOrnamentKey{GimmickId: 21011001}
	u.Gimmick.OrnamentProgress = map[GimmickOrnamentKey]GimmickOrnamentProgressState{bird: {BaseDatetime: now + day}, pile: {BaseDatetime: now + day}}
	CorrectFutureTimers(&u, now)
	CorrectFutureTimers(&u, now)
	if u.Status.StaminaUpdateDatetime != now || p.BattlePointUpdated != now || p.BattlePointMilli != 24000 || p.WinStreakUpdated != now-day {
		t.Fatal("timer reset or lost balance")
	}
	if p.RewardWeekVersion != last || len(p.Weekly) != 2 || p.Weekly[1].WeekVersion != unpaid {
		t.Fatal("lost unpaid result")
	}
	if u.Gimmick.OrnamentProgress[bird].BaseDatetime != now+day || u.Gimmick.OrnamentProgress[pile].BaseDatetime != now {
		t.Fatal("incorrect pickup reset")
	}
	SettleStamina(&u, 67000, now+3600000)
	if u.Status.StaminaMilliValue != 50000 {
		t.Fatal("stamina did not resume")
	}
}
