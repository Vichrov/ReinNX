//go:build nxtext

package memorydb

import (
	"bytes"
	"os"
	"testing"
)

func TestLanguageTables(t *testing.T) {
	tables := map[string][]byte{"first": {9, 7}}
	for i, n := range languageTables {
		raw := mustMarshal(t, []languageRow{{ID: 1, Lang: 1, Text: "JP"}, {ID: 1, Lang: 2, Text: "Hello"}})
		if i%2 == 0 {
			var err error
			raw, err = compressConfig(raw)
			if err != nil {
				t.Fatal(err)
			}
		}
		tables[n] = raw
	}
	input := encrypt(t, masterOf(t, tables, append([]string{"first"}, languageTables...)))
	if path := os.Getenv("NX_FIXTURE"); path != "" {
		if err := os.WriteFile(path, input, 0600); err != nil {
			t.Fatal(err)
		}
	}
	copy, _, err := TextLayer(input, nil)
	if err != nil || !bytes.Equal(copy, input) {
		t.Fatal(err)
	}
	words := map[string]string{"m_dokan_text.1": "Hello world", "m_gift_text.1": "\u0414\u0430"}
	result, _, err := TextLayer(input, words)
	if err != nil {
		t.Fatal(err)
	}
	_, out, err := TextLayer(result, nil)
	if err != nil {
		t.Fatal(err)
	}
	for k, v := range words {
		if out["en"][k] != v || out["ja"][k] != "JP" {
			t.Fatal(k)
		}
	}
	plain, err := decrypt(result)
	if err != nil {
		t.Fatal(err)
	}
	toc, b, err := parseHeader(plain)
	if err != nil || !bytes.Equal(b[:2], tables["first"]) || len(toc) != 6 {
		t.Fatal("table directory changed")
	}
	if _, _, err := TextLayer(input, map[string]string{"other": "bad"}); err == nil {
		t.Fatal("accepted unknown key")
	}
}
