# 背景の透過

「透過」のタブの仕組みと、モデルの選び方の材料。

## モデル
イラスト2枚と写真1枚で見た傾向。NASの時間は、625×626の写真1枚を、アプリから頼んで保存し終えるまで。CPUは `worker-python` と同じ5個分。

| モデル | 見えた傾向 | NASのGPU（CPU） | GTX 1050 Ti | 大きさ | ライセンス |
|---|---|---|---|---|---|
| ToonOut（イラスト） | 髪も帯も残す。花火や窓枠など、背景の一部も残る | 9秒（20秒） | 動かない。CPUに切り替わる | 440MB | MIT |
| BiRefNet（汎用） | イラストも写真も髪まで残す。手持ちの花火は消える | 8秒（21秒） | 未確認 | 440MB | MIT |

- 2つは同じ構造で、大きさも同じ。ToonOutがGTX 1050 Ti（4GB）で動かないのはメモリ不足とみられ、BiRefNetも同じ結果になる見込み。[1050 Tiの記録](evidence/cutout/gtx1050ti.txt)
- ToonOutの内部の解像度（1024）を下げればメモリは減るが、768では1割ほどの画素で判定が変わった。このため下げない
- 試して外したもの：BiRefNet-lite、RMBG-2.0（非商用のみ）、BEN3、ISNet-anime、ISNet-general-use、U²-Net

## 実行する場所
- **このPC**：GPUで動かし、失敗したらCPUでやり直す。どの画像も同じ大きさに直して処理するので、1枚が載らなければ、残りもCPUで処理する。GPUは、開始するたびに1枚目で試す
- **NAS**：`worker-python` 1.12以降に頼む。ワーカーはNASのGPU（Ryzen 5 PRO 4650GEのRadeon、Vulkan）で動かし、失敗するか60秒たっても終わらなければ、CPUでやり直す。使った装置は左下に出る。ワーカーが使えなければこのPCに切り替え、理由を左下に出す

NASのGPUはメインメモリを使うので、1050 Tiに載らないモデルも動く。使うメモリは約2.8GB。写真と集合絵の2枚で、GPUとCPUのマスクを比べると、前景と背景の判定が変わった画素は0.2%以下だった。

## 切り抜きと仕上げ
エンジンが作るのはマスク（前景ほど白い画像）だけで、切り抜きはアプリが行う。

1. **両端を揃える**：モデルは、はっきりした前景にも255ではなく254を返す。写真では6割の画素がそうなった。0～5を0、250～255を255にし、間はなだらかにつなぐ
2. **背景の色を抜く**：縁の半透明の画素から、背景の色を除く（Blur-Fusion）。元からあった透明は残す
3. **仕上げ**：「透明な部分」の選択に従う
   - そのまま：何もしない
   - 完全透過：不透明度50%を境に、透明か不透明のどちらかにする
   - 塗りつぶし：選んだ色を背景にする。透明はなくなるので、JPEGでも保存できる

## NASとの受け渡し
保存の変換（[#5](https://github.com/supakonkon/waifu2x_snowshell/issues/5)）と同じ `A:\temp\snowshell\{id}` を使う。違うのは次の点だけ。

```json
{"protocol": "snowshell-cutout-v1", "id": "…", "model": "BiRefNet-F16.gguf", "width": 1000, "height": 1500}
```
```json
{"protocol": "snowshell-cutout-v1", "id": "…", "state": "completed", "output": "mask.png", "mask_bytes": 46322, "device": "gpu"}
```

- `model` は、アプリが同梱するモデルと同じファイル名
- `device` は `gpu` か `cpu`。GPUで動かずCPUで処理したときは、理由が `note` に入る
- 1.11以前のワーカーは、この依頼に `snowshell-save-v1` の `failed` を返す。アプリはそれを見て、15秒待たずにこのPCへ切り替える

**ワーカーは1.13以降を使う。** 1.12以前は、しばらく依頼がないと、次の依頼に気づくまで12～45秒以上かかる。NASのカーネルが、SMBのフォルダーの一覧を使い回すため。アプリは15秒で諦めるので、NASが動いていても「NASが応答しないため」と出てPCで処理していた。1.13は、見るたびにフォルダーの削除を試みて失敗させる。カーネルはその時に覚えた一覧を捨てるので、次は読み直される。本当に消えないよう、`~keep` というファイルを置いておく。[実測](evidence/cutout/smb-listing.txt)

## 同梱物の作り方
`package.sh` の3つ目の引数に、次の2つを入れたフォルダーを渡す。SHA-256は `package.sh` にある。公式配布ZIPのフォルダーには [visioncpp-windows-x64-0.3.0.zip](https://github.com/Acly/vision.cpp/releases/tag/v0.3.0) も入れる。

| ファイル | 出所 |
|---|---|
| `BiRefNet-ToonOut-F16.gguf` | [Acly/BiRefNet-toonout-GGUF](https://huggingface.co/Acly/BiRefNet-toonout-GGUF) |
| `BiRefNet-F16.gguf` | [Acly/BiRefNet-GGUF](https://huggingface.co/Acly/BiRefNet-GGUF) |

どちらも [vision.cpp](https://github.com/Acly/vision.cpp) 0.3.0の公式の実行ファイル（GPUはVulkan）で動かす。

## テスト
`./build.sh test` でできる `cutout-test.exe` を、配布物と同じフォルダーに置いて動かす。使い方は `tests/cutout.cpp` の先頭にある。[結果](evidence/cutout/tests.txt)
