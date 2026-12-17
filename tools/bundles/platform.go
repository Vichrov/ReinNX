// The reader comes from Bunker 2.0.1 (MIT). Probe small Unity bundles before packing.
package main

import (
	"fmt"
	"io/fs"
	"lunar-tear/server/mobile/bundleplatform"
	"os"
	"path/filepath"
	"strings"
)

func checkPlatform(rev string) error {
	root := filepath.Join(rev, "assetbundle")
	if _, err := os.Stat(root); os.IsNotExist(err) && filepath.Base(rev) == "android" {
		root = filepath.Join(filepath.Dir(rev), "assetbundle")
	}
	seen, checked := 0, 0
	err := filepath.WalkDir(root, func(path string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if d.IsDir() || !strings.HasSuffix(path, ".assetbundle") || d.Type()&os.ModeSymlink != 0 {
			return nil
		}
		info, e := d.Info()
		if e != nil {
			return e
		}
		if info.Size() > 2<<20 {
			return nil
		}
		seen++
		raw, e := os.ReadFile(path)
		if e != nil {
			return e
		}
		p, e := bundleplatform.Of(raw, path)
		if e == nil {
			if p != bundleplatform.Android {
				return fmt.Errorf("Unity target %d (%s), Android required: %s", p, bundleplatform.Name(p), path)
			}
			checked++
		}
		if checked >= 3 || seen >= 64 {
			return fs.SkipAll
		}
		return nil
	})
	if err != nil {
		return err
	}
	if checked == 0 {
		return fmt.Errorf("no readable Android UnityFS bundle in %s", root)
	}
	fmt.Printf("Verified Android UnityFS platform in %d bundles\n", checked)
	return nil
}
