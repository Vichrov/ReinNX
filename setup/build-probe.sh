#!/usr/bin/env bash
# Build the host probe for tests on Linux x86_64.
set -euo pipefail
cd "$(dirname "$0")/../tools/bundles"
mkdir -p ../bin
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 go build -mod=vendor -tags platformonly -trimpath -buildvcs=false -ldflags="-s -w" -o ../bin/rein-platform-linux-amd64 .
