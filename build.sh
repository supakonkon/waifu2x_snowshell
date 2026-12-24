#!/bin/sh
# llvm-mingwのbinフォルダーをPATHに入れて実行する。成果物はbuild/に出る。
set -eu
cd "$(dirname "$0")"
W=third_party/libwebp
[ -e $W/src ] || git submodule update --init
mkdir -p build/webp
if [ ! -e build/libwebp.a ]; then
    # SIMD版は専用の命令セットで組み、実行時にCPUを見て選ばせる。
    for c in $W/src/dec/*.c $W/src/enc/*.c $W/src/dsp/*.c $W/src/utils/*.c $W/src/mux/*.c $W/src/demux/*.c $W/sharpyuv/*.c; do
        case $c in *_sse41.c) simd=-msse4.1;; *_avx2.c) simd=-mavx2;; *) simd=;; esac
        echo "x86_64-w64-mingw32-clang -c -O2 -DNDEBUG -DWEBP_USE_THREAD -DWEBP_HAVE_SSE2 -DWEBP_HAVE_SSE41 -DWEBP_HAVE_AVX2 $simd -I$W -I$W/src $c -o build/webp/$(echo "$c" | tr '/' '_').o"
    done | xargs -P "$(nproc)" -I{} sh -c '{}'
    x86_64-w64-mingw32-ar rcs build/libwebp.a build/webp/*.o
fi
CXX="x86_64-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -static -municode -I$W/src"
LIBS="build/libwebp.a -lole32 -loleaut32 -lwindowscodecs -luuid -lcomctl32 -lshell32 -lgdi32"
x86_64-w64-mingw32-windres -I src src/app.rc build/app.o
$CXX -s -mwindows src/Main.cpp src/Upscale.cpp src/Image.cpp build/app.o -o build/snowshell-lite.exe $LIBS
[ "${1:-}" != test ] || $CXX -I src tests/test.cpp src/Upscale.cpp src/Image.cpp -o build/test.exe $LIBS
