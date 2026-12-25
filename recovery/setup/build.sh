#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds prebuilt/igsi-setup. Go programs are not built by Soong; needs Go and an Android
# NDK (cgo: names are resolved by bionic, so that netd's DNS is used). The same source, Go and
# NDK give the same bytes. Tests, on Linux only: go test .
set -eu
cd "$(dirname "$0")"
NDK=${ANDROID_NDK_HOME:-$(ls -d "$HOME"/Library/Android/sdk/ndk/* "$HOME"/Android/Sdk/ndk/* 2>/dev/null | tail -1)}
CC=$(ls "$NDK"/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android34-clang)
CGO_ENABLED=1 GOOS=android GOARCH=arm64 CC="$CC" \
    go build -trimpath -buildvcs=false -ldflags="-s -w" -o ../../prebuilt/igsi-setup .
