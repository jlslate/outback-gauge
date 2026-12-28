#!/bin/bash
# Builds and runs the serial console against the Mac shim: see main.cpp.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="$ROOT/.pio/consoletest"
INC="-I$ROOT/tools/preview/shim -I$ROOT/src"

mkdir -p "$OUT"
clang++ -std=c++17 -O1 -Wall -Wextra -Wno-unused-parameter $INC -c "$ROOT/src/console.cpp" -o "$OUT/console.o"
clang++ -std=c++17 -O1 -Wall $INC -c "$ROOT/src/settings.cpp" -o "$OUT/settings.o"
clang++ -std=c++17 -O1 -Wall $INC -c "$HERE/main.cpp" -o "$OUT/main.o"
clang++ "$OUT/console.o" "$OUT/settings.o" "$OUT/main.o" -o "$OUT/consoletest"

"$OUT/consoletest"
