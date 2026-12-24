# AnimeSharpV4

[2x-AnimeSharpV4](https://github.com/Kim2091/Kim2091-Models/releases/tag/2x-AnimeSharpV4)（Kim2091、CC BY-NC-SA 4.0）のRCAN版を変換し、同梱の `realcugan-ncnn-vulkan.exe` で動かしている。GPUとCPUのどちらでも動く。

**既知の制約:** 描き込みの多い部分と平坦な部分が隣り合うと、分割の境界にごく薄い段差が出ることがある。測った範囲では最大2.7/255で、等倍ではほとんど見えない。

## 変換

重みはgitに入れていない。[リリース](https://github.com/Kim2091/Kim2091-Models/releases/tag/2x-AnimeSharpV4)から `2x-AnimeSharpV4_RCAN_fp16_op17.onnx` を取り、次を実行する。必要なPythonパッケージと確認した版はスクリプトの先頭にある。

```
python3 tools/animesharpv4.py 2x-AnimeSharpV4_RCAN_fp16_op17.onnx <出力フォルダー>
```

1. fp16の重みを、値はそのままfp32の計算グラフに直す。
2. pnnxでncnn形式へ変換する。
3. paramの最後の畳み込みの活性化を、Clip（公式ビルドにない）からReLUに変える。上限の丸めはエンジンの後処理が行う。
4. エンジンが足す余白36pxを切り落とす `Crop` を足す。

| ファイル | SHA-256 |
|---|---|
| 元の `2x-AnimeSharpV4_RCAN_fp16_op17.onnx` | `75af72e9a5bcb3bd948f5f41b177998a65309f4cb10ff3eb6e5b917de1f25f47` |
| `models-nose-animesharpv4/up2x-no-denoise.param` | `cce47a86dc4c14ef4bbb755d0d9b943e5e4c84657e3468b55dfd5f91884e8ca2` |
| `models-nose-animesharpv4/up2x-no-denoise.bin` | `ee61e7fcce8d4fa9875939a3fe4a7541b88f23bb4c371617569a6f981bda8070` |

フォルダー名の `models-nose` は、エンジンが余白の大きさを決めるのに使うため変えられない。

`realesrgan-ncnn-vulkan.exe` では動かない。公式ビルドが `Pooling` 層と `Reduction` 層を含まず、RCANの大域平均を計算できないため。Fast_RCAN_PU版は、偶数寸法の制約があり、分割したときの差も大きい（同じ画像で平均1.11、RCAN版は0.55）ため使わなかった。

## 確認の結果

差は0〜255の値。ONNXはonnxruntimeのCPUで実行した。GPUはソフトウェアVulkan（lavapipe）で、実機では試していない。

| 条件 | 結果 |
|---|---|
| 元のONNXとの差 | 同じ分割で計算したONNXと比べ、GPUは平均0.06・最大1、CPUは平均0.001・最大1 |
| fp16で黒画像やNaNにならない | 問題なし |
| 奇数サイズ | 問題なし。97×61（分割なし）でONNXとの差はGPUが平均0.05・最大1、CPUが平均0.01・最大1。451×301（分割あり）もGPUとCPUで動く |
| 透明あり、分割あり | 問題なし。451×301でGPUとCPUの透明度の差は最大1 |

451×301のGPUとCPUの色の差は、平均0.39・最大17（透明ありは平均0.49・最大17）。分割しない97×61では最大1なので、分割の大きさの違い（GPUは自動、CPUは128）によるもの。

## 継ぎ目

RCANは各層で画像全体の平均を使うため、タイルごとに平均が変わり、平坦な部分の明るさがわずかにずれる。単純なグラデーションや線画だけなら差は出ない。

| 平坦な部分の段差（描き込みとグラデーションの混在画像） | 境界の最大 | 境界の平均 | 境界以外の平均 |
|---|---|---|---|
| AnimeSharpV4 分割なし | 0.50 | 0.30 | 0.30 |
| AnimeSharpV4 分割128 | 2.09 | 0.95 | 0.29 |
| AnimeSharpV4 分割64 | 2.70 | 0.65 | 0.30 |
| AnimeSharpV4 分割400（空きVRAMが1.3GBを超えるときの自動値。別の大きめの画像） | 2.10 | 1.12 | 0.25 |
| waifu2x cunet 分割128 | 0.49 | 0.22 | 0.26 |
| Real-CUGAN se 分割128 | 0.74 | 0.20 | 0.23 |

画像: [継ぎ目](evidence/animesharpv4/seams.png)、[変換前後](evidence/animesharpv4/conversion.png)、[透明ありのGPUとCPU](evidence/animesharpv4/alpha.png)

なくすには、タイルを重ねて混ぜ合わせるか、統計をタイル間で揃えるエンジンの自作が要る。ONNX RuntimeとDirectMLに替えても、4GBのVRAMでは分割が必要で同じことが起きる。
