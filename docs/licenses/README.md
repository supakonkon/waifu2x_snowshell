# 同梱物のライセンス

配布ZIPの `licenses/` に入る文書の一覧。`package.sh` が組み立てる。このフォルダーの `.txt` は、公式リポジトリから版を固定して取ったもので、内容は変えていない。

| ファイル | 対象 | 出所 |
|---|---|---|
| `realesrgan-ncnn-vulkan.txt` | `engines/realesrgan/realesrgan-ncnn-vulkan.exe`（MIT。元になったrealsr-ncnn-vulkanの分を含む） | [xinntao/Real-ESRGAN-ncnn-vulkan `37026f4`](https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan/blob/37026f49824c5cf84062e7c6a5dd71445dcf610f/LICENSE)（v0.2.0） |
| `realesrgan.txt` | `engines/realesrgan/models/` のモデル（BSD-3-Clause） | [xinntao/Real-ESRGAN `685d429`](https://github.com/xinntao/Real-ESRGAN/blob/685d429c81888252bdb10f56c7754baededc3823/LICENSE)（v0.2.5.0） |
| `waifu2x.txt` | `engines/waifu2x/` のモデル（MIT） | [nagadomi/waifu2x `cc385f9`](https://github.com/nagadomi/waifu2x/blob/cc385f97a9debfe611316aabfd5d8bb30ba2dbeb/LICENSE) |
| `realcugan.txt` | `engines/realcugan/` のモデル（MIT。AnimeSharpV4は除く） | [bilibili/ailab `2799af7`](https://github.com/bilibili/ailab/blob/2799af78ef105b414cc4b796c67c8511acdcdf6f/Real-CUGAN/LICENSE) |
| `animesharpv4.txt` | `engines/realcugan/models-nose-animesharpv4/`（CC BY-NC-SA 4.0） | `docs/animesharpv4-license.txt` |
| `ncnn.txt` | `cpu/realesrgan-cpu.exe` と、`engines/waifu2x/` のexeに入っているncnn | submodule `third_party/ncnn` |
| `ncnn-2022.txt` | ほかの3つの公式エンジンのexeに入っている2022年のncnn（著作権者の表記だけが違う） | [Tencent/ncnn `6125c9f`](https://github.com/Tencent/ncnn/blob/6125c9f47cd14b589de0521350668cf9d3d37e3c/LICENSE.txt) |
| `glslang.txt` | waifu2xとReal-CUGANのexeに入っているglslang | [KhronosGroup/glslang `86ff4bc`](https://github.com/KhronosGroup/glslang/blob/86ff4bca1ddc7e2262f119c16e7228d0efb67610/LICENSE.txt) |
| `glslang-2022.txt` | `realesrgan-ncnn-vulkan.exe` に入っているglslang | [KhronosGroup/glslang `4afd691`](https://github.com/KhronosGroup/glslang/blob/4afd69177258d0636f78d2c4efb823ab6382a187/LICENSE.txt) |
| `dirent.txt` | 公式エンジンのexeに入っている `win32dirent.h`（MIT） | [tronkko/dirent `39c1f1b`](https://github.com/tronkko/dirent/blob/39c1f1bc98ef3326237d03006f35d7dd44620e43/LICENSE)（1.24。著作権の表記が `win32dirent.h` と同じ版） |
| `libwebp.txt` | 本体と公式エンジンに入っているlibwebp | submodule `third_party/libwebp` |
| `libavif.txt` | 本体に入っているlibavif（同梱のlibyuvとdav1d由来の部分を含む） | submodule `third_party/libavif` |
| `libaom.txt` | 本体に入っているlibaomと、その同梱物 | submodule `third_party/aom` |
| `llvm-openmp.txt` | `cpu/libomp.dll` と、自作のexeに入っているlibc++、libunwind、compiler-rt | llvm-mingwの `LICENSE.TXT` |
| `vision.cpp.txt` | `engines/cutout-ggml/`（MIT） | 公式配布物の `LICENSE` |
| `onnxruntime.txt` | `engines/cutout-onnx/onnxruntime.dll`（MIT。第三者の分を含む） | NuGetの `Microsoft.ML.OnnxRuntime.DirectML` 1.24.4 |
| `directml.txt` | `engines/cutout-onnx/DirectML.dll`（Microsoftのライセンス） | NuGetの `Microsoft.AI.DirectML` 1.15.4 |
| `dinov3.txt` | `engines/cutout-models/ben3.onnx` に含まれるDINOv3 | [facebookresearch/dinov3 `6876159`](https://github.com/facebookresearch/dinov3/blob/6876159a11b4df116f30f667f8c9888617df0751/LICENSE.md) |
| `mingw-w64.txt` | 自作のexeと `cpu/libomp.dll` に入っているMinGW-w64のランタイム | llvm-mingwの `COPYING.MinGW-w64-runtime.txt` |

- 透過のモデルの出所とライセンスは、`engines/cutout-models/LICENSES.txt`。
- 「自作のexe」と「本体」は、`snowshell-lite.exe`、`gpu-check.exe`、`cpu/realesrgan-cpu.exe`、`engines/cutout-onnx/cutout-onnx.exe`。
- Snowshell Lite自身と派生元（MIT）は、ZIPのいちばん上の `LICENSE`。
- waifu2x-ncnn-vulkanとrealcugan-ncnn-vulkanのexe（MIT、nihui）は、公式配布物に付いている `engines/waifu2x/LICENSE` と `engines/realcugan/LICENSE`。`cpu/` にある同名のexeも同じ文書。
- `vcomp140.dll` は、公式配布物に付いているMicrosoftのVisual C++ランタイム。ライセンス文は付いていない。
