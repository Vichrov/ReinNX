//go:build nxtext

package memorydb

import (
	"bytes"
	"fmt"
	"github.com/vmihailenco/msgpack/v5"
)

// These are the five LanguageType tables in Bunker's android_master_text.py.
// A separate helper runs only on the PC. Never modify the user's input.
var languageTables = []string{"m_dokan_text", "m_gift_text", "m_navi_cut_in_text", "m_webview_mission_title_text", "m_webview_panel_mission_complete_flavor_text"}

type languageRow struct {
	_    struct{} `msgpack:",array"`
	ID   int32
	Lang int32
	Text string
}

func TextLayer(data []byte, words map[string]string) ([]byte, map[string]map[string]string, error) {
	result := map[string]map[string]string{"en": {}, "ja": {}, "ko": {}}
	for _, name := range languageTables {
		plain, err := decrypt(data)
		if err != nil {
			return nil, nil, err
		}
		toc, blob, err := parseHeader(plain)
		if err != nil {
			return nil, nil, err
		}
		entry, ok := toc[name]
		if !ok || entry[0] < 0 || entry[1] <= 0 || entry[0] > len(blob)-entry[1] {
			return nil, nil, fmt.Errorf("missing or invalid table %s", name)
		}
		raw := blob[entry[0] : entry[0]+entry[1]]
		rows, err := decompressAndUnmarshal[languageRow](raw)
		if err != nil {
			return nil, nil, fmt.Errorf("%s: %w", name, err)
		}
		dirty := false
		for i, r := range rows {
			if r.Lang < 1 || r.Lang > 3 {
				continue
			}
			key := fmt.Sprintf("%s.%d", name, r.ID)
			if v := words[key]; r.Lang == 2 && v != "" && v != r.Text {
				rows[i].Text = v
				dirty = true
			}
			result[[]string{"", "ja", "en", "ko"}[r.Lang]][key] = rows[i].Text
		}
		if !dirty {
			continue
		}
		updated, err := msgpack.Marshal(rows)
		if err != nil {
			return nil, nil, err
		}
		if tag, _, err := msgpack.NewDecoder(bytes.NewReader(raw)).DecodeExtHeader(); err == nil && tag == lz4ExtCode {
			updated, err = compressConfig(updated)
			if err != nil {
				return nil, nil, err
			}
		}
		data, err = replaceOne(toc, blob, name, updated)
		if err != nil {
			return nil, nil, err
		}
	}
	for k, v := range words {
		if result["en"][k] != v {
			return nil, nil, fmt.Errorf("unmatched master key %s", k)
		}
	}
	return data, result, nil
}
