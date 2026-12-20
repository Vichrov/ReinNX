//go:build nxtext

package main

import (
	"encoding/json"
	"fmt"
	"lunar-tear/server/internal/masterdata/memorydb"
	"os"
	"reflect"
)

func check(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
func main() {
	if len(os.Args) != 4 {
		check(fmt.Errorf("expected master, translations or -, destination"))
	}
	data, err := os.ReadFile(os.Args[1])
	check(err)
	var words map[string]string
	if os.Args[2] != "-" {
		encoded, err := os.ReadFile(os.Args[2])
		check(err)
		check(json.Unmarshal(encoded, &words))
	}
	updated, rows, err := memorydb.TextLayer(data, words)
	check(err)
	if os.Args[2] == "-" {
		updated, err = json.Marshal(rows)
		check(err)
	} else {
		_, again, err := memorydb.TextLayer(updated, nil)
		check(err)
		if !reflect.DeepEqual(rows, again) {
			check(fmt.Errorf("master readback mismatch"))
		}
	}
	check(os.WriteFile(os.Args[3], updated, 0600))
}
