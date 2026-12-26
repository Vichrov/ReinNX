package store

import (
	"encoding/json"
	"testing"
)

func TestNXExtIndependentChanges(t *testing.T) {
	var legacy ExtState
	if err := json.Unmarshal([]byte(`{"boxMonth":{"7":202611},"beginner":{"campaignId":8}}`), &legacy); err != nil {
		t.Fatal(err)
	}
	legacy.AutoConverts = []AutoConvertState{{FromCount: 10}}
	legacy.PanelPagesImported = map[int32]int64{2: 3}
	legacy.LevelBonusKept = map[int32]int32{4: 5}
	legacy.Pvp.OpponentDecks = map[int64]int32{3: 9}
	legacy.Pvp.SeasonResult = &PvpWeeklyResult{FinalPoint: 70}
	legacy.Pvp.EarlierSeasonResults = []PvpWeeklyResult{{FinalPoint: 2}}
	for name, change := range map[string]func(*ExtState){
		"box":        func(s *ExtState) { s.BoxMonth[7]++ },
		"beginner":   func(s *ExtState) { s.Beginner.CampaignId++ },
		"comeback":   func(s *ExtState) { s.Comeback.Datetime++ },
		"conversion": func(s *ExtState) { s.AutoConverts[0].FromCount++ },
		"bonus":      func(s *ExtState) { s.LevelBonusKept[4]++ },
		"pages":      func(s *ExtState) { s.PanelPagesImported[2]++ },
		"deck":       func(s *ExtState) { s.Pvp.OpponentDecks[3]++ },
		"season":     func(s *ExtState) { s.Pvp.SeasonResult.FinalPoint++ },
		"earlier":    func(s *ExtState) { s.Pvp.EarlierSeasonResults[0].FinalPoint++ },
	} {
		copy := legacy.Clone()
		if !copy.Equal(legacy) {
			t.Fatalf("%s initial clone", name)
		}
		change(&copy)
		if copy.Equal(legacy) || legacy.Equal(copy) {
			t.Fatalf("%s lost", name)
		}
	}
}
