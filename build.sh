#!/bin/sh
# llvm-mingwのbinフォルダーをPATHに入れて実行する。成果物はbuild/に出る。
set -eu
cd "$(dirname "$0")"
mkdir -p build
CXX="x86_64-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -static -municode"
LIBS="-lole32 -loleaut32 -lwindowscodecs -luuid -lcomctl32 -lshell32 -lgdi32"
x86_64-w64-mingw32-windres -I src src/app.rc build/app.o
$CXX -s -mwindows src/Main.cpp src/Upscale.cpp src/Image.cpp build/app.o -o build/snowshell-lite.exe $LIBS
[ "${1:-}" != test ] || $CXX -I src tests/test.cpp src/Upscale.cpp src/Image.cpp -o build/test.exe $LIBS
