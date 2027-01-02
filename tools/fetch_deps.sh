#!/bin/sh
# 使い方: tools/fetch_deps.sh <出力先>。package.shに渡すファイルを取得して、<出力先>/zips、cutout、sharpに置く。
# onnxとnumpyの入ったpython3を使う（.github/workflows/release.yml）。pnnxは公式の実行ファイルを取得する。
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1/zips" "$1/cutout" "$1/sharp"
out=$(cd "$1" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/snowshell-deps.XXXXXX")
trap 'rm -rf "$work"' EXIT

get() {   # get <保存先> <SHA-256> <URL>
    curl -fsSL --retry 5 --retry-all-errors -o "$1" "$3"
    echo "$2  $1" | sha256sum -c
}
G=https://github.com
H=https://huggingface.co

get "$out/zips/waifu2x-ncnn-vulkan-20250915-windows.zip" 7425be94b94e4c8f37a1e433ac0e0100c43790e2c37418f4b65d8235adfbdc87 \
    $G/nihui/waifu2x-ncnn-vulkan/releases/download/20250915/waifu2x-ncnn-vulkan-20250915-windows.zip
get "$out/zips/waifu2x-ncnn-vulkan-20220728-windows.zip" 3f60ba0b26763c602cb75178c2051bf0c46f3cc9d13975a052a902773988a34b \
    $G/nihui/waifu2x-ncnn-vulkan/releases/download/20220728/waifu2x-ncnn-vulkan-20220728-windows.zip
get "$out/zips/realcugan-ncnn-vulkan-20220728-windows.zip" c6e08d46c11704b1e3a1ada9ddd591cb5005f52f132136c8633ba25def400e01 \
    $G/nihui/realcugan-ncnn-vulkan/releases/download/20220728/realcugan-ncnn-vulkan-20220728-windows.zip
get "$out/zips/realesrgan-ncnn-vulkan-20220424-windows.zip" abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d \
    $G/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip
get "$out/zips/visioncpp-windows-x64-0.3.0.zip" 2d2d424da8b835f15e86bbda69892eaa5d4eb362b104e7e9cf108f83b1b52e26 \
    $G/Acly/vision.cpp/releases/download/v0.3.0/visioncpp-windows-x64-0.3.0.zip
get "$out/cutout/BiRefNet-ToonOut-F16.gguf" 0ee521ea2a66d84f5f2b0196acaace8d2c3081bec49d725efe774f3465687689 \
    $H/Acly/BiRefNet-toonout-GGUF/resolve/6432acdc89baac1dd8bf3a59caa0e527580740e0/BiRefNet-ToonOut-F16.gguf
get "$out/cutout/BiRefNet-F16.gguf" 5d5fd824c8fb2c1a65fc4345458b2e78777d949418385ea7bba5a9f104364d77 \
    $H/Acly/BiRefNet-GGUF/resolve/4f6018e2f35cedf26c8ddf0fec1475252f8ba280/BiRefNet-F16.gguf

get "$work/pnnx.zip" 6cfff631178e02e62542e72bf14e0045dfce62095bbc1f633176e9c0778ab8a6 \
    $G/pnnx/pnnx/releases/download/20261020/pnnx-20261020-linux.zip
unzip -q -j "$work/pnnx.zip" pnnx-20261020-linux/pnnx -d "$work/bin"
chmod +x "$work/bin/pnnx"
get "$work/animesharpv4.onnx" 75af72e9a5bcb3bd948f5f41b177998a65309f4cb10ff3eb6e5b917de1f25f47 \
    $G/Kim2091/Kim2091-Models/releases/download/2x-AnimeSharpV4/2x-AnimeSharpV4_RCAN_fp16_op17.onnx
PATH="$work/bin:$PATH" python3 "$here/animesharpv4.py" "$work/animesharpv4.onnx" "$out/sharp"
