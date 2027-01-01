# 背景の透過

「透過」のタブの仕組みと、モデルの選び方の材料。

## モデル
イラスト2枚と写真1枚で見た傾向。NASの時間は、625×626の写真1枚を、アプリから頼んで保存し終えるまで。CPUは `worker-python` と同じ5個分。

| モデル | 見えた傾向 | NASのGPU（CPU） | GTX 1050 Ti | 大きさ | ライセンス |
|---|---|---|---|---|---|
| ToonOut（イラスト） | 髪も帯も残す。花火や窓枠など、背景の一部も残る | 9秒（20秒） | 動かない。CPUに切り替わる | 440MB | MIT |
| BiRefNet（汎用） | イラストも写真も髪まで残す。手持ちの花火は消える | 8秒（21秒） | 未確認 | 440MB | MIT |
| BiRefNet-lite（汎用・軽量） | 写真の髪がきれい。暗い背景に重なる帯が欠けた | 5秒（8秒） | 約1.5秒 | 89MB | MIT |
| RMBG-2.0（汎用・非商用のみ） | 人物と手持ちの花火を残し、余計な物は少ない | 8秒（20秒） | 未確認 | 440MB | CC BY-NC 4.0 |
| BEN3（汎用） | 人物と手持ちの花火を残す。足元の物など、背景の一部も残る | 8秒（12秒） | 未確認 | 434MB | MITとDINOv3 License |

- ToonOut、BiRefNet、RMBG-2.0は同じ構造で、大きさも同じ。ToonOutがGTX 1050 Ti（4GB）で動かないのはメモリ不足とみられ、残りの2つも同じ結果になる見込み。[1050 Tiの記録](evidence/cutout/gtx1050ti.txt)
- ToonOutの内部の解像度（1024）を下げればメモリは減るが、768では1割ほどの画素で判定が変わった。このため下げない
- ISNet-anime、ISNet-general-use、U²-Netも試し、外した。写真で背景が残る、複数人の絵で人物が消える、のどちらかが起きたため

## 実行する場所
- **このPC**：GPUで動かし、失敗したらCPUでやり直す。どの画像も同じ大きさに直して処理するので、1枚が載らなければ、残りもCPUで処理する。GPUは、開始するたびに1枚目で試す
- **NAS**：`worker-python` 1.12以降に頼む。ワーカーはNASのGPU（Ryzen 5 PRO 4650GEのRadeon、Vulkan）で動かし、失敗するか60秒たっても終わらなければ、CPUでやり直す。使った装置は左下に出る。ワーカーが使えなければこのPCに切り替え、理由を左下に出す

NASのGPUはメインメモリを使うので、1050 Tiに載らない大きなモデルも動く。使うメモリは、大きい3つで約2.8GB、BiRefNet-liteで約1.4GB。写真と集合絵の2枚で、GPUとCPUのマスクを比べると、前景と背景の判定が変わった画素は0.2%以下だった（BEN3は写真1枚で0.07%）。

どちらも作るのはマスク（前景ほど白い画像）だけで、切り抜きはアプリが行う。縁の半透明の画素からは、背景の色を抜く（Blur-Fusion）。元からあった透明は残す。

## NASとの受け渡し
保存の変換（[#5](https://github.com/supakonkon/waifu2x_snowshell/issues/5)）と同じ `A:\temp\snowshell\{id}` を使う。違うのは次の点だけ。

```json
{"protocol": "snowshell-cutout-v1", "id": "…", "model": "BiRefNet-lite-F16.gguf", "width": 1000, "height": 1500}
```
```json
{"protocol": "snowshell-cutout-v1", "id": "…", "state": "completed", "output": "mask.png", "mask_bytes": 46322, "device": "gpu"}
```

- `model` は、アプリが同梱するモデルと同じファイル名。ワーカーの `ben3.onnx` は、重みを16bitにしたもの。NASのGPUで9秒かかる計算が5秒になる
- `device` は `gpu` か `cpu`。GPUで動かずCPUで処理したときは、理由が `note` に入る
- 1.11以前のワーカーは、この依頼に `snowshell-save-v1` の `failed` を返す。アプリはそれを見て、15秒待たずにこのPCへ切り替える

## 同梱物の作り方
`package.sh` の3つ目の引数に、次の5つを入れたフォルダーを渡す。SHA-256は `package.sh` にある。公式配布ZIPのフォルダーには [visioncpp-windows-x64-0.3.0.zip](https://github.com/Acly/vision.cpp/releases/tag/v0.3.0) も入れる。

| ファイル | 出所 |
|---|---|
| `BiRefNet-ToonOut-F16.gguf` | [Acly/BiRefNet-toonout-GGUF](https://huggingface.co/Acly/BiRefNet-toonout-GGUF) |
| `BiRefNet-F16.gguf`、`BiRefNet-lite-F16.gguf` | [Acly/BiRefNet-GGUF](https://huggingface.co/Acly/BiRefNet-GGUF) |
| `ben3.onnx` | [rembgの配布物](https://github.com/danielgatis/rembg/releases/tag/v0.0.0) |
| `RMBG-2.0-F16.gguf` | rembgの `bria-rmbg-2.0.onnx`（SHA-256 `5b486f08200f513f460da46dd701db5fbb47d79b4be4b708a19444bcd4e79958`）を `tools/rmbg2gguf.py` で変換 |

RMBG-2.0を変換するのは、軽くするため。1024MBが440MBに、CPUでのメモリが約14GB（設定を絞って約8GB）から約4GBになる。3枚で比べて、前景と背景の判定が変わった画素は0.8%以下だった。

GGUFの4つは [vision.cpp](https://github.com/Acly/vision.cpp) 0.3.0の公式の実行ファイル（GPUはVulkan）、BEN3は自作の `cutout-onnx.exe`（ONNX Runtime 1.24.4、GPUはDirectML）で動かす。

## テスト
`./build.sh test` でできる `cutout-test.exe` を、配布物と同じフォルダーに置いて動かす。使い方は `tests/cutout.cpp` の先頭にある。[結果](evidence/cutout/tests.txt)
