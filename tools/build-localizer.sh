#!/usr/bin/env bash
# Requires the Go 1.24+ toolchain. All Go dependencies are vendored.
set -euo pipefail
cd "$(dirname "$0")/bundles"
export CGO_ENABLED=0
go test -mod=vendor ./...
mkdir -p ../bin
GOOS=windows GOARCH=amd64 go build -mod=vendor -trimpath -buildvcs=false -ldflags="-s -w" -o ../bin/rein-bundles.exe .
GOOS=linux GOARCH=amd64 go build -mod=vendor -trimpath -buildvcs=false -ldflags="-s -w" -o ../bin/rein-bundles-linux-amd64 .
