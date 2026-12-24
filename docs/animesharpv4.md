# AnimeSharpV4 の検討結果：採用しない

[2x-AnimeSharpV4](https://github.com/Kim2091/Kim2091-Models/releases/tag/2x-AnimeSharpV4)（CC BY-NC-SA 4.0）。変換と動作はできたが、平坦な部分にタイルの継ぎ目が見えるため採用しなかった。

## 試したこと

RCAN版を使った。Fast_RCAN_PU版は偶数寸法の制約があり、分割したときの差も大きい（同じ画像で平均1.11、RCAN版は0.55）ため外した。

1. fp16のONNX（SHA-256: `75af72e9a5bcb3bd948f5f41b177998a65309f4cb10ff3eb6e5b917de1f25f47`）の重みを値はそのままfp32にし、pnnxでncnn形式へ変換した。問題なく変換できた。
2. 予定していた `realesrgan-ncnn-vulkan.exe` では動かない。公式ビルドが `Pooling` 層と `Reduction` 層を含まず、RCANの大域平均を計算できない。
3. 同梱の `realcugan-ncnn-vulkan.exe` では、GPUとCPUのどちらでも動いた。`models-nose-animesharpv4/up2x-no-denoise.{param,bin}` として置き、paramの最後を次のように変えた。
   - 最後の畳み込みの活性化を、Clip（公式ビルドにない）からReLUに変える。上限の丸めはエンジンの後処理が行う
   - エンジンが足す余白36pxを切り落とす `Crop` を足す（`-23309=2,36,36 -23310=2,-36,-36 -23311=2,1,2`）

## 条件ごとの結果

ONNXはonnxruntimeのCPUで実行した。差は0〜255の値。GPUはソフトウェアVulkan（lavapipe）で、実機では試していない。

| 条件 | 結果 |
|---|---|
| 元のONNXとの差 | 合格。同じ分割で計算したONNXと比べ、GPUは平均0.06・最大1、CPUは平均0.001・最大1 |
| fp16で黒画像やNaNにならない | 合格 |
| 奇数サイズ | 合格（97×61、CPUのみ） |
| 透明あり | 未確認。Real-CUGANのCPU処理は分割した透明画像で落ちる。本体で回避したが、このモデルでは試していない |
| タイルの継ぎ目が見えない | **不合格** |

RCANは各層で画像全体の平均を使うため、タイルごとに平均が変わり、平坦な部分の明るさがずれる。単純なグラデーションや線画だけなら差は出ない。描き込みの多いタイルと平坦なタイルが隣り合うと、境界に沿ってまっすぐな段差が出る。

| 平坦な部分の段差（描き込みとグラデーションの混在画像） | 境界の最大 | 境界の平均 | 境界以外の平均 |
|---|---|---|---|
| AnimeSharpV4 分割なし | 0.50 | 0.30 | 0.30 |
| AnimeSharpV4 分割128 | 2.09 | 0.95 | 0.29 |
| AnimeSharpV4 分割64 | 2.70 | 0.65 | 0.30 |
| AnimeSharpV4 分割400（空きVRAMが1.3GBを超えるときの自動値。別の大きめの画像） | 2.10 | 1.12 | 0.25 |
| waifu2x cunet 分割128 | 0.49 | 0.22 | 0.26 |
| Real-CUGAN se 分割128 | 0.74 | 0.20 | 0.23 |

画像: [継ぎ目](evidence/animesharpv4/seams.png)、[変換前後](evidence/animesharpv4/conversion.png)

## ONNX Runtime + DirectML の案

実装していない。4GBのVRAMでは分割が必要で、継ぎ目の原因が残る。配布物は `onnxruntime.dll` 17MBと `DirectML.dll` 19MB、モデル31MBの計約67MB増え、分割・透明・進み具合・エラー検出を持つCLIを自作して保守することになる。

## 再検討するなら

タイルを重ねて混ぜ合わせるか、Real-CUGANのように統計をタイル間で揃える処理が要る。どちらもエンジンの自作になる。
