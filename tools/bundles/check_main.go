//go:build platformonly

// The standalone Setup helper only verifies the Unity platform.
package main

import (
	"flag"
	"fmt"
	"os"
)

func main() {
	rev := flag.String("revision", "", "Android revision folder")
	check := flag.Bool("check-platform", false, "verify Android UnityFS platform")
	flag.Parse()
	if !*check || *rev == "" || flag.NArg() != 0 {
		flag.Usage()
		os.Exit(2)
	}
	if err := checkPlatform(*rev); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
