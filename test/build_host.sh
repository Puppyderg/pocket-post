#!/bin/bash
# Builds the PC test version. usage: build_host.sh [folder with gcc.exe]   (or have a Windows gcc, such as w64devkit, on the PATH)
cd "$(dirname "$0")/.." || exit 1
g="${1:-$(dirname "$(command -v gcc)")}"; g=$(realpath "$g"); mkdir -p test/build
tls=('-DMBEDTLS_CONFIG_FILE="config.h"' -I3ds/mbedtls -I3ds/mbedtls/include)
if [ ! test/build/tls/libtls.a -nt 3ds/mbedtls/config.h ]; then       # slow, so only when it changes
  mkdir -p test/build/tls; rm -f test/build/tls/*; n=0
  while read -r c; do c=${c%$'\r'}; PATH="$g:$PATH" "$g/gcc.exe" -O2 -D_WIN32_WINNT=0x0601 "${tls[@]}" -c "3ds/mbedtls/library/$c.c" -o "test/build/tls/$c.o" & n=$((n+1)); [ $((n % 6)) = 0 ] && wait; done < 3ds/mbedtls/files.txt; wait
  "$g/ar.exe" rcs test/build/tls/libtls.a test/build/tls/*.o || exit 1
fi
PATH="$g:$PATH" "$g/gcc.exe" -g -O1 -Wall -Wextra -Wno-format-truncation -D_WIN32_WINNT=0x0601 -D_FILE_OFFSET_BITS=64 "-DAPP_PORT=test_port()" -DAPP_LISTEN=INADDR_LOOPBACK \
  "${tls[@]}" test/host.c 3ds/source/{server,ui,sha256,pake,updates}.c test/build/tls/libtls.a -o test/build/host.exe -static -lws2_32 -ladvapi32 -lm || exit 1
"$g/gcc.exe" -g -O1 -Wall -Wextra -Wno-format-truncation -D_WIN32_WINNT=0x0601 "-DPORT=test_port()" -DLISTEN=INADDR_LOOPBACK -DPOCKETPOST -DPP_TEST -Itest/fake \
  test/host_game.c library/pocketpost.c -o test/build/host_game.exe -static -lws2_32 -lwinmm -lm
