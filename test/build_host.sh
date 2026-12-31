#!/bin/bash
# Builds the PC test version. usage: build_host.sh [folder with gcc.exe]   (or have a Windows gcc, such as w64devkit, on the PATH)
cd "$(dirname "$0")/.." || exit 1
g="${1:-$(dirname "$(command -v gcc)")}"; g=$(realpath "$g"); mkdir -p test/build
PATH="$g:$PATH" "$g/gcc.exe" -g -O1 -Wall -Wextra -Wno-format-truncation -D_WIN32_WINNT=0x0601 -D_FILE_OFFSET_BITS=64 \
  test/host.c 3ds/source/{server,ui,sha256,pake}.c -o test/build/host.exe -static -lws2_32 -ladvapi32 -lm
