#!/bin/sh
# llvm-mingwのbinフォルダーをPATHに入れて実行する。成果物はbuild/に出る。
set -eu
cd "$(dirname "$0")"
W=third_party/libwebp
N=third_party/ncnn
A=third_party/libavif
O=third_party/aom
[ -e $W/src ] && [ -e $N/src ] && [ -e $A/src ] && [ -e $O/av1 ] || git submodule update --init
mkdir -p build/webp
nuget() (   # 名前 版 SHA-256。build/<名前>に展開する
    [ ! -e "build/$1" ] || exit 0
    curl -sSfL "https://api.nuget.org/v3-flatcontainer/$1/$2/$1.$2.nupkg" -o "build/$1.zip"
    echo "$3  build/$1.zip" | sha256sum -c
    unzip -q "build/$1.zip" -d "build/$1.part" && mv "build/$1.part" "build/$1"
)
nuget microsoft.ml.onnxruntime.directml 1.24.4 57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681
nuget microsoft.ai.directml 1.15.4 4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9
if [ ! -e build/libwebp.a ]; then
    # SIMD版は専用の命令セットで組み、実行時にCPUを見て選ばせる。
    for c in $W/src/dec/*.c $W/src/enc/*.c $W/src/dsp/*.c $W/src/utils/*.c $W/src/mux/*.c $W/src/demux/*.c $W/sharpyuv/*.c; do
        case $c in *_sse41.c) simd=-msse4.1;; *_avx2.c) simd=-mavx2;; *) simd=;; esac
        echo "x86_64-w64-mingw32-clang -c -O2 -DNDEBUG -DWEBP_USE_THREAD -DWEBP_HAVE_SSE2 -DWEBP_HAVE_SSE41 -DWEBP_HAVE_AVX2 $simd -I$W -I$W/src $c -o build/webp/$(echo "$c" | tr '/' '_').o"
    done | xargs -P "$(nproc)" -I{} sh -c '{}'
    x86_64-w64-mingw32-ar rcs build/libwebp.a build/webp/*.o
fi
if [ ! -e build/aom/libaom.a ]; then   # pthreadはWindows標準のスレッドで代用させる
    cmake -S $O -B build/aom -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DAOM_TARGET_CPU=x86_64 -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++ \
        -DCMAKE_HAVE_LIBC_PTHREAD=0 -DCMAKE_HAVE_PTHREADS_CREATE=0 -DCMAKE_HAVE_PTHREAD_CREATE=0 -DTHREADS_HAVE_PTHREAD_ARG=0 -DENABLE_DOCS=0 -DENABLE_EXAMPLES=0 -DENABLE_TESTS=0 -DENABLE_TESTDATA=0 -DENABLE_TOOLS=0
    ninja -C build/aom aom
fi
if [ ! -e build/libavif.a ]; then
    mkdir -p build/avif
    for c in $A/src/*.c $A/third_party/libyuv/source/*.c; do   # libyuvは最小限の写し
        case $c in */codec_aom.c) ;; */codec_*) continue;; esac
        echo "x86_64-w64-mingw32-clang -c -O2 -DNDEBUG -DAVIF_CODEC_AOM -DAVIF_CODEC_AOM_ENCODE -DAVIF_CODEC_AOM_DECODE -I$A/include -I$A/third_party/libyuv/include -I$O -Ibuild/aom $c -o build/avif/$(echo "$c" | tr '/' '_').o"
    done | xargs -P "$(nproc)" -I{} sh -c '{}'
    x86_64-w64-mingw32-ar rcs build/libavif.a build/avif/*.o
fi
if [ ! -e build/ncnn/src/libncnn.a ]; then   # CPU処理だけ使う
    cmake -S $N -B build/ncnn -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++ \
        -DNCNN_VULKAN=OFF -DNCNN_INT8=OFF -DNCNN_BF16=OFF -DNCNN_BUILD_TOOLS=OFF -DNCNN_BUILD_EXAMPLES=OFF -DNCNN_BUILD_BENCHMARK=OFF
    ninja -C build/ncnn
fi
CXX="x86_64-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -static -municode -I$W/src -I$A/include"
LIBS="build/libwebp.a build/libavif.a build/aom/libaom.a -lole32 -loleaut32 -lwindowscodecs -luuid -lcomctl32 -lshell32 -lgdi32"
x86_64-w64-mingw32-windres -I src src/app.rc build/app.o
mkdir -p build/cpu
M=$(dirname "$(command -v x86_64-w64-mingw32-clang)")/../x86_64-w64-mingw32
$CXX -s -mwindows src/Main.cpp src/Upscale.cpp src/Nas.cpp src/Image.cpp build/app.o -o build/snowshell-lite.exe $LIBS
$CXX -s src/Check.cpp src/Upscale.cpp src/Nas.cpp src/Image.cpp build/app.o -o build/gpu-check.exe $LIBS
$CXX -s -Wno-unused-parameter -I$N/src -Ibuild/ncnn/src src/EsrganCpu.cpp src/Image.cpp build/ncnn/src/libncnn.a "$M/lib/libomp.dll.a" -o build/cpu/realesrgan-cpu.exe $LIBS
x86_64-w64-mingw32-clang -s -Os -shared -nostdlib src/novulkan.c -o build/cpu/vulkan-1.dll
cp "$M/bin/libomp.dll" build/cpu/
$CXX -s -isystem build/microsoft.ml.onnxruntime.directml/build/native/include -isystem build/microsoft.ai.directml/include src/CutOnnx.cpp src/Image.cpp -o build/cutout-onnx.exe $LIBS -ldxgi
if [ "${1:-}" = test ]; then
    $CXX -I src tests/test.cpp src/Upscale.cpp src/Nas.cpp src/Image.cpp -o build/test.exe $LIBS
    $CXX -I src tests/cutout.cpp src/Upscale.cpp src/Nas.cpp src/Image.cpp -o build/cutout-test.exe $LIBS
fi
