# syntax=docker/dockerfile:1
FROM golang:1.25.8-bookworm AS go
FROM python:3.12-slim-bookworm AS server
COPY --from=go /usr/local/go /usr/local/go
ENV PATH="/usr/local/go/bin:$PATH" GOTOOLCHAIN=local
WORKDIR /work/bunker
RUN pip install --no-cache-dir pyelftools==0.32
COPY bunker/go.mod bunker/go.sum ./
RUN go mod download
COPY bunker/ ./
RUN python3 build.py /work/rnx.pie && python3 pack.py /work/rnx.pie /work/rnx.apb

FROM devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282 AS switch
WORKDIR /src
COPY Makefile VERSION build-wsl.sh ./
COPY tools/build_fixture.sh tools/
COPY tests/arm64/ tests/arm64/
COPY native/ native/
COPY runtime/ runtime/
COPY vendor/nghttp2/ vendor/nghttp2/
COPY vendor/vln-audio/ vendor/vln-audio/
COPY --from=server /work/rnx.apb romfs/rnx.apb
RUN bash build-wsl.sh --clean

FROM scratch AS output
COPY --from=switch /src/build/rein-nx.nro /src/build/rein-nx.elf /
COPY --from=switch /src/romfs/ /romfs/
