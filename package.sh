#!/bin/sh
# 使い方: ./package.sh <公式配布ZIPのフォルダー> <tools/animesharpv4.pyの出力フォルダー> <透過のモデルのフォルダー>。build.shの後に実行する。dist/に配布用のZIPを作る。
set -eu
zips=$(cd "$1" && pwd)
sharp=$(cd "$2" && pwd)/models-nose-animesharpv4
cutout=$(cd "$3" && pwd)
cd "$(dirname "$0")"
work=$(mktemp -d "${TMPDIR:-/tmp}/snowshell.XXXXXX")
trap 'rm -rf "$work"' EXIT
(cd "$zips" && sha256sum -c) <<S
7425be94b94e4c8f37a1e433ac0e0100c43790e2c37418f4b65d8235adfbdc87  waifu2x-ncnn-vulkan-20250915-windows.zip
3f60ba0b26763c602cb75178c2051bf0c46f3cc9d13975a052a902773988a34b  waifu2x-ncnn-vulkan-20220728-windows.zip
c6e08d46c11704b1e3a1ada9ddd591cb5005f52f132136c8633ba25def400e01  realcugan-ncnn-vulkan-20220728-windows.zip
abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d  realesrgan-ncnn-vulkan-20220424-windows.zip
2d2d424da8b835f15e86bbda69892eaa5d4eb362b104e7e9cf108f83b1b52e26  visioncpp-windows-x64-0.3.0.zip
S
(cd "$cutout" && sha256sum -c) <<S
0ee521ea2a66d84f5f2b0196acaace8d2c3081bec49d725efe774f3465687689  BiRefNet-ToonOut-F16.gguf
5d5fd824c8fb2c1a65fc4345458b2e78777d949418385ea7bba5a9f104364d77  BiRefNet-F16.gguf
7b5397a2c98d66677f8f74317774bbeac49dbb321b8a3dc744af913db71d4fa5  BiRefNet-lite-F16.gguf
52cbb52d10c3834418c20b9afacfc1a1089cb14581a2e5e3cb88bc6483aa5a5f  RMBG-2.0-F16.gguf
798ff57f5cd8eef08eb8475f663369644ace44af14e2f3f261146e2322379af2  ben3.onnx
S
(cd "$sharp" && sha256sum -c) <<S
cce47a86dc4c14ef4bbb755d0d9b943e5e4c84657e3468b55dfd5f91884e8ca2  up2x-no-denoise.param
ee61e7fcce8d4fa9875939a3fe4a7541b88f23bb4c371617569a6f981bda8070  up2x-no-denoise.bin
S
for z in waifu2x-ncnn-vulkan-20250915 waifu2x-ncnn-vulkan-20220728 realcugan-ncnn-vulkan-20220728 realesrgan-ncnn-vulkan-20220424; do
    mkdir "$work/$z"
    unzip -q "$zips/$z-windows.zip" -d "$work/$z"
done
out=$work/snowshell-lite
mkdir -p "$out/engines/realesrgan" "$out/licenses" dist
cp -r build/cpu build/snowshell-lite.exe build/gpu-check.exe README.md LICENSE "$out/"
cp docs/howto.txt "$out/HOWTO.txt"
cp -r "$work"/waifu2x-ncnn-vulkan-20250915/* "$out/engines/waifu2x"
cp -r "$work"/realcugan-ncnn-vulkan-20220728/* "$out/engines/realcugan"
mkdir "$out/engines/realcugan/models-nose-animesharpv4"
cp "$sharp/up2x-no-denoise.param" "$sharp/up2x-no-denoise.bin" "$out/engines/realcugan/models-nose-animesharpv4/"
cp -r "$work"/realesrgan-ncnn-vulkan-20220424/realesrgan-ncnn-vulkan.exe "$work"/realesrgan-ncnn-vulkan-20220424/vcomp140.dll "$work"/realesrgan-ncnn-vulkan-20220424/models "$out/engines/realesrgan/"
mkdir "$out/engines/cutout-ggml" "$out/engines/cutout-onnx" "$out/engines/cutout-models"
unzip -q -j "$zips/visioncpp-windows-x64-0.3.0.zip" 'bin/*' -d "$out/engines/cutout-ggml"
unzip -q -p "$zips/visioncpp-windows-x64-0.3.0.zip" LICENSE > "$out/licenses/vision.cpp.txt"
ort=build/microsoft.ml.onnxruntime.directml; dml=build/microsoft.ai.directml
cp build/cutout-onnx.exe $ort/runtimes/win-x64/native/onnxruntime.dll $dml/bin/x64-win/DirectML.dll "$out/engines/cutout-onnx/"
cat $ort/LICENSE $ort/ThirdPartyNotices.txt > "$out/licenses/onnxruntime.txt"
cat $dml/LICENSE.txt $dml/ThirdPartyNotices.txt > "$out/licenses/directml.txt"
for f in BiRefNet-ToonOut-F16.gguf BiRefNet-F16.gguf BiRefNet-lite-F16.gguf RMBG-2.0-F16.gguf ben3.onnx; do cp "$cutout/$f" "$out/engines/cutout-models/"; done
cp docs/cutout-models.txt "$out/engines/cutout-models/LICENSES.txt"
cp "$work"/waifu2x-ncnn-vulkan-20220728/*/waifu2x-ncnn-vulkan.exe "$work"/waifu2x-ncnn-vulkan-20220728/*/vcomp140.dll \
    "$work"/realcugan-ncnn-vulkan-20220728/*/realcugan-ncnn-vulkan.exe "$out/cpu/"
cp docs/licenses/* "$out/licenses/"   # どれが何のためのものかはREADME.md
cp third_party/ncnn/LICENSE.txt "$out/licenses/ncnn.txt"
cp docs/animesharpv4-license.txt "$out/licenses/animesharpv4.txt"
cp third_party/libwebp/COPYING "$out/licenses/libwebp.txt"
cp third_party/libavif/LICENSE "$out/licenses/libavif.txt"   # 同梱のlibyuvとdav1d由来の部分を含む
a=third_party/aom
for f in LICENSE PATENTS third_party/libyuv/LICENSE third_party/fastfeat/LICENSE third_party/vector/LICENSE third_party/x86inc/LICENSE; do printf '==== %s ====\n\n' "$f"; cat "$a/$f"; echo; done > "$out/licenses/libaom.txt"
m=$(dirname "$(command -v x86_64-w64-mingw32-clang)")/..
cp "$m/LICENSE.TXT" "$out/licenses/llvm-openmp.txt"
cp "$m/x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt" "$out/licenses/mingw-w64.txt"
rm -f dist/snowshell-lite.zip
(cd "$work" && zip -qr -X "$OLDPWD/dist/snowshell-lite.zip" snowshell-lite)
(cd dist && sha256sum snowshell-lite.zip | tee snowshell-lite.zip.sha256)
