//go:build !platformonly

// Rebuild only affected English TextAssets. Output is a new revision overlay.
package main

import (
	"crypto/md5"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"lunar-tear/server/internal/translation"
	"os"
	"path/filepath"
	"strings"
)

type pack struct {
	Format   int
	Language string
	Game     map[string]string
}

func run(rev, language, dest string) error {
	if _, err := os.Lstat(dest); !os.IsNotExist(err) {
		return errors.New("choose a new output directory")
	}
	p, err := os.ReadFile(language)
	if err != nil {
		return err
	}
	var ru pack
	if err = json.Unmarshal(p, &ru); err != nil {
		return err
	}
	if ru.Format != 1 || ru.Language == "" || len(ru.Game) == 0 {
		return errors.New("expected a Bunker v1 pack with game entries")
	}
	list, err := os.ReadFile(filepath.Join(rev, "list.bin"))
	if err != nil {
		return err
	}
	n, entries, err := translation.ParseList(list)
	if err != nil {
		return err
	}
	parent := filepath.Dir(dest)
	if err = os.MkdirAll(parent, 0755); err != nil {
		return err
	}
	tmp, err := os.MkdirTemp(parent, ".nx-text-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(tmp)
	changes := map[string]translation.Entry{}
	affected := 0
	for _, e := range entries {
		if !strings.HasPrefix(e.Path, "text)en)") {
			continue
		}
		relative := strings.ReplaceAll(e.Path, ")", "/") + ".assetbundle"
		if !filepath.IsLocal(relative) || strings.ContainsAny(relative, "\\:") || strings.Contains("/"+relative+"/", "/../") {
			return fmt.Errorf("unsafe path %q", relative)
		}
		file := filepath.Join("assetbundle", filepath.FromSlash(relative))
		original, err := os.ReadFile(filepath.Join(rev, file))
		if err != nil {
			return fmt.Errorf("%s: %w", file, err)
		}
		updated, crc, changed, err := translation.RebuildText(original, e.Path, func(text string) (string, bool) {
			out, n := translation.ReplaceValues(text, ru.Game)
			affected += n
			return out, n != 0
		})
		if err != nil {
			return fmt.Errorf("%s: %w", file, err)
		}
		if !changed {
			continue
		}
		target := filepath.Join(tmp, file)
		if err = os.MkdirAll(filepath.Dir(target), 0755); err != nil {
			return err
		}
		if err = os.WriteFile(target, updated, 0644); err != nil {
			return err
		}
		hash := md5.Sum(updated)
		e.MD5 = hex.EncodeToString(hash[:])
		e.CRC = crc
		e.Size = uint64(len(updated))
		changes[e.ObjectID] = e
	}
	if affected == 0 {
		return errors.New("no English rows matched this pack")
	}
	result, err := translation.PatchList(list, n+1, changes, nil)
	if err != nil {
		return err
	}
	if err = os.WriteFile(filepath.Join(tmp, "list.bin"), result, 0644); err != nil {
		return err
	}
	if err = os.Rename(tmp, dest); err != nil {
		return err
	}
	fmt.Printf("Repacked %d rows in %d bundles, revision %d -> %d\n", affected, len(changes), n, n+1)
	return nil
}
func main() {
	rev := flag.String("revision", "", "directory containing list.bin and assetbundle/")
	p := flag.String("pack", "", "Bunker v1 language pack")
	out := flag.String("out", "", "new overlay directory")
	check := flag.Bool("check-platform", false, "verify Android UnityFS platform")
	indexed := flag.Bool("indexed", false, "use a stock ReinNX packed server directory")
	number := flag.Uint64("number", 0, "new list revision")
	flag.Parse()
	if *indexed {
		if err := packed(*rev, *out, *p, *number); err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		return
	}
	if *check {
		if err := checkPlatform(*rev); err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		return
	}
	if *rev == "" || *p == "" || *out == "" {
		flag.Usage()
		os.Exit(2)
	}
	if err := run(*rev, *p, *out); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
