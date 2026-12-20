//go:build !platformonly

package main

import (
	"bytes"
	"crypto/md5"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"lunar-tear/server/internal/translation"
	"os"
	"path/filepath"
	"strings"
	"unicode/utf8"
)

const stride = 116
const patchPart = 9999

type catalogue map[string]map[string]string

func lines(s string, m map[string]string) {
	for _, line := range strings.Split(s, "\n") {
		key, v, ok := strings.Cut(strings.TrimSuffix(line, "\r"), ":")
		key = strings.TrimSpace(key)
		if ok && key != "" && !strings.HasPrefix(key, "//") {
			m[key] = v
		}
	}
}

// Resolve opaque object IDs through the stock Setup index. No user-supplied
// asset path or translation key becomes a filesystem path.
func packed(root, dest, packFile string, rev uint64) error {
	index, err := os.ReadFile(filepath.Join(root, "objects.idx"))
	if err != nil {
		return err
	}
	if len(index) == 0 || len(index)%stride != 0 {
		return fmt.Errorf("invalid objects.idx")
	}
	list, err := os.ReadFile(filepath.Join(root, "list.bin"))
	if err != nil {
		return err
	}
	base, entries, err := translation.ParseList(list)
	if err != nil {
		return err
	}
	slots := map[string][]byte{}
	var prev string
	for off := 0; off < len(index); off += stride {
		row := index[off : off+stride]
		end := bytes.IndexByte(row[:96], 0)
		if end <= 0 || string(row[:end]) <= prev || binary.LittleEndian.Uint32(row[96:]) >= patchPart {
			return fmt.Errorf("expected a stock, sorted PC index; use the original Setup output")
		}
		prev = string(row[:end])
		slots[prev] = row[96:]
	}
	exporting := packFile == ""
	cat := catalogue{}
	var changes = map[string]translation.Entry{}
	var values = map[string]string{}
	var part *os.File
	var pos uint64
	if !exporting {
		data, err := os.ReadFile(packFile)
		if err != nil {
			return err
		}
		if err = json.Unmarshal(data, &values); err != nil {
			return err
		}
		if rev <= base || rev > 2147483647 {
			return fmt.Errorf("invalid revision %d (base %d)", rev, base)
		}
		part, err = os.OpenFile(filepath.Join(dest, "part-9999.bin"), os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
		if err != nil {
			return err
		}
		defer part.Close()
	}
	seen := map[string]bool{}
	matched := map[string]bool{}
	for _, e := range entries {
		if !strings.HasPrefix(e.Path, "text)") {
			continue
		}
		if !strings.HasPrefix(e.Path, "text)en)") && !(exporting && (strings.HasPrefix(e.Path, "text)ja)") || strings.HasPrefix(e.Path, "text)ko)"))) {
			continue
		}
		slot, ok := slots["assetbundle|"+e.ObjectID]
		if !ok || seen[e.ObjectID] {
			return fmt.Errorf("missing or duplicate bundle %s", e.Path)
		}
		seen[e.ObjectID] = true
		seg := binary.LittleEndian.Uint32(slot)
		off := binary.LittleEndian.Uint64(slot[4:])
		n := binary.LittleEndian.Uint64(slot[12:])
		if n == 0 || n > 64<<20 || off+n > 1<<30 || off > 1<<30 {
			return fmt.Errorf("invalid extent %s", e.Path)
		}
		f, err := os.Open(filepath.Join(root, fmt.Sprintf("part-%04d.bin", seg)))
		if err != nil {
			return err
		}
		raw := make([]byte, n)
		_, err = f.ReadAt(raw, int64(off))
		f.Close()
		if err != nil {
			return err
		}
		if !strings.EqualFold(fmt.Sprintf("%x", md5.Sum(raw)), e.MD5) {
			return fmt.Errorf("digest mismatch: %s", e.Path)
		}
		item := map[string]string{}
		valid := true
		updated, crc, dirty, err := translation.RebuildText(raw, e.Path, func(s string) (string, bool) {
			if !utf8.ValidString(s) {
				valid = false
			}
			lines(s, item)
			if exporting {
				return s, false
			}
			v, count := translation.ReplaceValues(s, values)
			return v, count != 0
		})
		if err != nil || !valid {
			return fmt.Errorf("cannot read %s (UTF-8 %t): %v", e.Path, valid, err)
		}
		if exporting {
			cat[e.Path] = item
			continue
		}
		for k := range item {
			if v, ok := values[k]; ok {
				matched[k] = true
				item[k] = v
			}
		}
		if !dirty {
			continue
		}
		check := map[string]string{}
		_, _, _, err = translation.RebuildText(updated, e.Path, func(s string) (string, bool) { lines(s, check); return s, false })
		if err != nil || len(check) != len(item) {
			return fmt.Errorf("readback failed: %s", e.Path)
		}
		for k, v := range item {
			if actual, ok := check[k]; !ok || actual != v {
				return fmt.Errorf("readback mismatch: %s / %s", e.Path, k)
			}
		}
		e.Size = uint64(len(updated))
		e.CRC = crc
		e.MD5 = fmt.Sprintf("%x", md5.Sum(updated))
		if pos+e.Size > 1<<30 {
			return fmt.Errorf("text patch exceeds 1 GiB")
		}
		if _, err = part.Write(updated); err != nil {
			return err
		}
		binary.LittleEndian.PutUint32(slot, patchPart)
		binary.LittleEndian.PutUint64(slot[4:], pos)
		binary.LittleEndian.PutUint64(slot[12:], e.Size)
		changes[e.ObjectID] = e
		pos += e.Size
	}
	if len(seen) == 0 {
		return fmt.Errorf("no text bundles in list.bin")
	}
	if exporting {
		data, err := json.Marshal(cat)
		if err != nil {
			return err
		}
		return os.WriteFile(dest, data, 0600)
	}
	if len(matched) != len(values) {
		return fmt.Errorf("%d unknown game keys", len(values)-len(matched))
	}
	if pos == 0 {
		if _, err = part.Write([]byte{0}); err != nil {
			return err
		}
	} // replace any previous overlay on restore
	if err = part.Close(); err != nil {
		return err
	}
	patched, err := translation.PatchList(list, rev, changes, nil)
	if err != nil {
		return err
	}
	if base == 0 {
		// A zero revision may have been omitted by a protobuf writer.
		if v, _, err := translation.ParseList(patched); err == nil && v == 0 {
			patched = append(binary.AppendUvarint([]byte{8}, rev), patched...)
		}
	}
	got, again, err := translation.ParseList(patched)
	if err != nil || got != rev || len(again) != len(entries) {
		return fmt.Errorf("catalogue revision check failed")
	}
	for _, e := range again {
		if other, ok := changes[e.ObjectID]; ok && other != e {
			return fmt.Errorf("catalogue mismatch: %s", e.Path)
		}
	}
	if err = os.WriteFile(filepath.Join(dest, "objects.idx"), index, 0600); err != nil {
		return err
	}
	fmt.Printf("%d bundles changed, %d bytes\n", len(changes), pos)
	return os.WriteFile(filepath.Join(dest, "list.bin"), patched, 0600)
}
