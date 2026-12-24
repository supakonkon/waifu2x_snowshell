#!/bin/sh
# llvm-mingwのbinフォルダーをPATHに入れて実行する。成果物はbuild/に出る。
set -eu
cd "$(dirname "$0")"
W=third_party/libwebp
N=third_party/ncnn
[ -e $W/src ] && [ -e $N/src ] || git submodule update --init
mkdir -p build/webp
if [ ! -e build/libwebp.a ]; then
    # SIMD版は専用の命令セットで組み、実行時にCPUを見て選ばせる。
    for c in $W/src/dec/*.c $W/src/enc/*.c $W/src/dsp/*.c $W/src/utils/*.c $W/src/mux/*.c $W/src/demux/*.c $W/sharpyuv/*.c; do
        case $c in *_sse41.c) simd=-msse4.1;; *_avx2.c) simd=-mavx2;; *) simd=;; esac
        echo "x86_64-w64-mingw32-clang -c -O2 -DNDEBUG -DWEBP_USE_THREAD -DWEBP_HAVE_SSE2 -DWEBP_HAVE_SSE41 -DWEBP_HAVE_AVX2 $simd -I$W -I$W/src $c -o build/webp/$(echo "$c" | tr '/' '_').o"
    done | xargs -P "$(nproc)" -I{} sh -c '{}'
    x86_64-w64-mingw32-ar rcs build/libwebp.a build/webp/*.o
fi
if [ ! -e build/ncnn/src/libncnn.a ]; then   # CPU処理だけ使う
    cmake -S $N -B build/ncnn -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++ \
        -DNCNN_VULKAN=OFF -DNCNN_INT8=OFF -DNCNN_BF16=OFF -DNCNN_BUILD_TOOLS=OFF -DNCNN_BUILD_EXAMPLES=OFF -DNCNN_BUILD_BENCHMARK=OFF
    ninja -C build/ncnn
fi
CXX="x86_64-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -static -municode -I$W/src"
LIBS="build/libwebp.a -lole32 -loleaut32 -lwindowscodecs -luuid -lcomctl32 -lshell32 -lgdi32"
x86_64-w64-mingw32-windres -I src src/app.rc build/app.o
mkdir -p build/cpu
M=$(dirname "$(command -v x86_64-w64-mingw32-clang)")/../x86_64-w64-mingw32
$CXX -s -mwindows src/Main.cpp src/Upscale.cpp src/Image.cpp build/app.o -o build/snowshell-lite.exe $LIBS
$CXX -s src/Check.cpp src/Upscale.cpp src/Image.cpp build/app.o -o build/gpu-check.exe $LIBS
$CXX -s -Wno-unused-parameter -I$N/src -Ibuild/ncnn/src src/EsrganCpu.cpp src/Image.cpp build/ncnn/src/libncnn.a "$M/lib/libomp.dll.a" -o build/cpu/realesrgan-cpu.exe $LIBS
x86_64-w64-mingw32-clang -s -Os -shared -nostdlib src/novulkan.c -o build/cpu/vulkan-1.dll
cp "$M/bin/libomp.dll" build/cpu/
[ "${1:-}" != test ] || $CXX -I src tests/test.cpp src/Upscale.cpp src/Image.cpp -o build/test.exe $LIBS
