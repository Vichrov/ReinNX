package store

import (
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/model"
)

// CorrectFutureTimers adapts Bunker 2.12 pullBackFutureDays to the older
// Ext.Pvp layout used in NX snapshots. No new fields or balance resets.
func CorrectFutureTimers(u *UserState, now int64) {
	if u == nil || now <= 0 {
		return
	}
	p := &u.Ext.Pvp
	for _, ts := range []*int64{&u.PortalCageStatus.DropItemStartDatetime, &u.Status.StaminaUpdateDatetime, &p.BattlePointUpdated, &p.WinStreakUpdated, &p.DefenseChecked, &u.Explore.LatestPlayDatetime} {
		*ts = min(*ts, now)
	}
	for k, spot := range u.Gimmick.OrnamentProgress {
		if spot.BaseDatetime > now && model.IsLostItems(k.GimmickId) {
			spot.BaseDatetime = now
			u.Gimmick.OrnamentProgress[k] = spot
		}
	}
	week := gametime.WeeklyVersion(now)
	p.WeekVersion = min(p.WeekVersion, week)
	if p.RewardWeekVersion < week {
		return
	}
	var prior int64
	keep := make([]PvpWeeklyResult, 0, len(p.Weekly))
	for _, result := range p.Weekly {
		if result.WeekVersion < week {
			prior = max(prior, result.WeekVersion)
		} else if result.WeekVersion <= p.RewardWeekVersion {
			// Discard only future results already paid on the old clock.
			continue
		}
		keep = append(keep, result)
	}
	p.Weekly = keep
	p.RewardWeekVersion = prior
}
