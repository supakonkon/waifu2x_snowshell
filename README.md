# Snowshell Lite

[waifu2x_snowshell](https://github.com/YukihoAA/waifu2x_snowshell)（MIT、`a204b97`）からの派生。静止画の拡大と、背景の透過を行うWindows 10/11用GUI。通信はしない（変換や透過をNASに頼むときも、`A:\` にファイルを置いて受け取るだけ）。

- **ライセンスと配布物**：このリポジトリのソースコードと自作バイナリ（`snowshell-lite.exe`、`gpu-check.exe`、`cpu/realesrgan-cpu.exe`、`cpu/vulkan-1.dll`）は [MIT License](LICENSE)。GitHub Releasesで配布するZIPには、外部エンジン（MIT / BSD-3-Clause）と、変換済みモデル `2x-AnimeSharpV4`（作者は [Kim2091](https://github.com/Kim2091/Kim2091-Models/releases/tag/2x-AnimeSharpV4)、[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)。ONNXからncnnに変換し、一部の層を変えている）も入っている。**このため、モデルを含む配布ZIPの利用と再配布は非営利（NonCommercial）に限る。** `engines/realcugan/models-nose-animesharpv4/` フォルダーを除けば、MIT / BSD-3-Clause / Apache-2.0系のみになる。詳しくは同梱の `licenses/animesharpv4.txt` と、[下の節](#animesharpv4のライセンス)。
- **動作要件**：Windows 10 / 11（x64）と、**Microsoft Visual C++ 2015–2022 再頒布可能パッケージ（x64）**。同梱の公式エンジンが使うため。`vcomp140.dll` などのVisual C++ランタイムは、配布ZIPに入れていない。

ウィンドウの上のタブで「画像」と「音源」を切り替える。「画像」の使い方は次のとおりで、「音源」は[音源の監査](#音源の監査)。

1. 画像かフォルダーをウィンドウへドロップ
2. 右の設定欄で、上から順に「拡大」（アルゴリズムとノイズ除去）、「大きさ」（倍率、長辺、短辺、MPのどれか）、「保存」（形式、変換する場所、保存先）を選ぶ
3. 「拡大開始」を押す（Enterでも始まる。途中でやめるときは、同じ場所の「中止」かEsc。一覧から外すときはDelete）

画像は `名前_アルゴリズム_x2.png` の形で保存し（長辺指定は `_3840px`、短辺指定は `_short2160px`、MP指定は `_8mp`）、既存ファイルは上書きしない（同じ名前があれば `_1`、`_2` と番号を足す）。保存先は「元画像と同じ」か `A:\` から選ぶ。

| 保存先 | 1枚ずつ入れた画像 | フォルダーごと入れた画像 |
|---|---|---|
| 元画像と同じ | 元画像と同じ場所 | 元フォルダーの隣の `フォルダー名_upscaled\` |
| `A:\` | `A:\` の直下 | `A:\フォルダー名_upscaled\` |

フォルダーの中の構造は、どちらでも保つ。保存先は「拡大開始」を押したときに決まるので、画像を入れた後でも変えられる。`A:\` に書き込めないときは、拡大を始めずに理由を出す。

「変換する場所」では、WebPとAVIFへの変換を、このPCとNASのどちらで行うかを選ぶ（[下](#変換する場所)）。

アルゴリズムは waifu2x、Real-CUGAN、Real-ESRGAN、AnimeSharpV4。入力はPNG・JPEG・WebP・AVIF・BMP・TIFF・GIF（先頭の1枚）、出力はPNG・可逆WebP・JPEG・AVIFと、AVIFと可逆WebPの小さい方。

## 動作

- MPは総画素数での指定で、1MPは1024×1024（1,048,576画素）。0.1〜256で、小数も使える。縦横比は保つので、たとえば1000×1500を8MPにすると2365×3547になる。
- どの指定方法でも、元画像の方が大きいときは処理しない。
- 目標以上になる最小の倍率で拡大し、余りは縮小して指定サイズに合わせる。複数回拡大するときの2回目以降はノイズ除去を掛けない。
- 処理装置はGTX 1050 Tiを想定し、選ぶ欄はない。GPUがあれば使い、なければ最初からCPUで処理する。GPUが複数あれば単体GPUを優先する。
- GPU処理に失敗したり真っ黒な画像が返ったりしたら、分割を128、64と細かくして再試行し、最後にその画像だけCPUで処理して、次の画像でまたGPUを試す。GPUが見えなくなったときと、小さな見本の画像も処理できない状態が2枚続いたときは、残りの画像を初めからCPUで処理する。
- 使っている装置は、ウィンドウの左下に出る。CPUに切り替えたときは理由を橙色で出し、マウスを重ねるとエラーの詳細も出る。CPUで拡大した画像は「完了」が橙色になる。画像ごとの装置は、画像にマウスを重ねたときの説明に出る。
- 選んだアルゴリズムの強みと弱みは、欄の下に短く出る。一覧を開いて項目にマウスを重ねると、省略のない説明が左に出る。Real-CUGANの標準とProの説明は、ノイズ除去「控えめ」で調べたもの。
- CPU処理はどのアルゴリズムでも使えるが、とても遅い。TTAは無効になる。
- AnimeSharpV4は、描き込みと平坦な部分が隣り合うところに、ごく薄い段差が出ることがある（[詳細](docs/animesharpv4.md)）。
- EXIFの向きは画素に反映する。RGB画像とWebP、AVIFのICCプロファイルは引き継ぐ。その他のメタデータは引き継がない。
- 透明部分のある画像は、JPEGを選んでもPNGで保存する。
- WebPの出力は1辺16383pxまで。アニメーションWebPは読めない。
- 「AVIF（4:4:4・高画質）」は、色を間引かない10bitの非可逆。見た目に劣化がない画質に合わせてある（[根拠と測定結果](docs/avif.md)）。透明度は劣化しない。1辺32768px、約2億6800万画素まで。
- 「AVIFとWebPの小さい方」は、上のAVIFと可逆WebPを両方作り、小さい方だけを残す。保存した形式とサイズは（どの形式でも）画像の下に、もう一方のサイズはマウスを重ねたときの説明に出る。片方しか作れなければそれを残す。写真や描き込みの多い絵はAVIF、単純な図はWebPになりやすい。
- AVIFは同梱の復号器で読み、10bit以上は8bitに落とす。HDR（PQ・HLG）とアニメーションは読めない。

## 変換する場所

拡大と保存は並行して進む。ある画像を保存している間に次の画像を拡大し、保存待ちが2枚たまったら、空くまで拡大を待つ。

WebP（可逆）、AVIF、「小さい方」は、変換をNASに任せられる。PNGとJPEGは、いつもこのPCで保存する。NASを選んでも、拡大、縮小、保存先への書き出しはPCで行うので、元画像と保存先はNASから見えない場所でもよい。

- 必要なもの：PCのRAMディスク `A:\` をNASから読み書きできることと、NASで [`worker-python`](https://github.com/supakonkon/waifu2x_snowshell/issues/5) の1.11以降が動いていること
- 最終寸法のPNGを `A:\temp\snowshell\<番号>\` に置き、できた画像を受け取ったらフォルダーごと消す。中止や切り替えのときは依頼を取り消し、ワーカーが消す。返事のないワーカーに代わって、アプリが消すこともある
- 可逆WebPは、どちらで変換しても画素が同じになる。AVIFの設定も同じだが、NASのlibavifとlibaomは版が古く、画質は同等以上で、サイズは多くの絵や写真で1.2〜1.7倍になる。このため「小さい方」で残る形式が、PCと違うことがある（[測定結果](docs/avif.md#nasで変換したとき)）
- NASが使えないときは、止まらずにこのPCで変換し、左下に理由を橙色で出す。マウスを重ねると詳細も出る。画像の下の「完了」には、変換した場所を（NAS）か（PC）で付ける

| 状況 | このPCで変換する画像 |
|---|---|
| `A:\` がない、または書き込めない。依頼から15秒たっても返事がない | その画像と、残りの画像 |
| NASが変換に失敗した。返事から5分たっても終わらない。画像を受け渡しできない | その画像だけ |
| 80MPを超える | その画像だけ（NASには頼まない） |

## 実機確認

ZIPをすべて展開してから `gpu-check.exe` をダブルクリックすると、全アルゴリズムを本体と同じ処理で動かす。GPUは2000×1500、CPUは200×150の画像を使い、GPU名、成否、所要時間、使った装置、切り替えの経過を隣の `gpu-check-result.txt` に書く。

GTX 1050 TiのWindows PCでは、GPUとCPUの全アルゴリズムが成功した（[結果](docs/evidence/kit/gtx1050ti.txt)）。このとき調べたのは上の範囲だけで、新しい画面、AVIF、短辺とMPの指定、`A:\` への保存、NASでの変換、途中でGPUを失う場合、複数のGPUは実機で確かめていない。IrfanViewでの表示も未確認。

## AnimeSharpV4のライセンス

モデルの作者は [Kim2091](https://github.com/Kim2091/Kim2091-Models/releases/tag/2x-AnimeSharpV4)、ライセンスは [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)。ncnn形式に変換し、一部の層を変えて同梱している。**配布ZIPにはこのモデルが入っているので、ZIPを再配布するときは、作者名と改変の表示に加え、非営利であることと、モデルを同じライセンスで渡すことが条件になる。** 条件を避けたいときは `engines/realcugan/models-nose-animesharpv4/` を除く（このアルゴリズムだけ使えなくなる）。詳しくはZIPの `licenses/animesharpv4.txt`。

## 透過

「透過」のタブで、モデルと実行する場所を選んで「透過開始」を押す。大きさは変えず、`名前_cut-モデル.png` の形で保存する（完全透過は `-hard`、塗りつぶしは `-ffffff` のように色を足す）。フォルダーごと入れた画像は `フォルダー名_cutout\` に置く。JPEGを選んでいても、塗りつぶしのとき以外は、透明を持てるPNGで保存する。

| 透明な部分 | 仕上がり |
|---|---|
| そのまま | 縁の半透明を残す |
| 完全透過 | 半透明をなくし、不透明度50%を境に、透明か不透明のどちらかにする |
| 塗りつぶし | 選んだ色を背景にする。透明はなくなる |

拡大が終わると、一覧の画像は拡大後の画像に入れ替わる。そのまま「透過」のタブで続けられる。

実行する場所は、このPC（GPUを使い、動かなければCPU）かNAS（`worker-python` 1.12以降。NASのGPUを使い、動かなければCPU。NASが使えなければこのPC）。モデルごとの特徴、速さ、出所は [docs/cutout.md](docs/cutout.md)。

## 画像の解析

「画像」の「解析」タブは、参照画像として使えるかを用途別に見るためのもの。このPCだけで動き、元画像は読むだけで、拡大も補正もしない。

1. 画像をドロップして「解析開始」を押す
2. 画像を選び（Ctrl+クリックやドラッグで複数も可）、用途をCharacter Face、Character Body、Style Face、Style Bodyから選ぶ。用途は解析の前でも後でも変えられ、変えても測り直さない

| 欄 | 中身 |
|---|---|
| 実測 | 形式（WebPは可逆か非可逆か）、縦横とMP、EXIFの向き、ICCプロファイルの有無と名前、透明と半透明の割合、絵のある範囲と、画像の端に接する所 |
| 等倍で確認 | 用途ごとの、目で見る所 |
| 未測定 | 圧縮による劣化、顔や部位の大きさ、色被り、白飛び。測っていないので、問題がないという意味ではない |

「端に接する所」は透明部分のある画像だけに出る。用途は、アプリを閉じると残らない。

## 音源の監査

「音源」のタブは、音源に残っている帯域を調べる。音源かフォルダーをドロップして「監査開始」を押す。

- 残っている実効周波数と、高域の遮断の有無を表示する
- 複数の音源は、高域がどれだけ残っているかを比べる（32件まで）
- 周波数スペクトルを重ねて表示する
- 結果はJSONで保存できる

解析は、`A:\` を通してNASの `worker-python` 1.14以降が行う。元のファイルは変更しない。指標と判定の条件は [docs/audio.md](docs/audio.md)。

## ビルド

[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) の `bin` をPATHに入れて `./build.sh`。CMakeとNinja、NASMも使う。libwebp、ncnn、libavif、libaomはsubmoduleで、初回に自動で取得する。`./build.sh test` で `build/test.exe` も作る。`tests/run.sh` は、GPUあり・なし・途中の故障や、NASの返事の有無などをWineで再現して確かめる。項目 `worker` を指定すると、本物の `worker-python` とのやり取りも試せる。`./package.sh <公式配布ZIPのフォルダー> <変換したモデルのフォルダー> <透過のモデルのフォルダー>` は、ZIPとモデルのSHA-256を照合して下の配置を組み立て、`dist/` にZIPを作る。同梱物のライセンス文も `licenses/` に入れる（[一覧と出所](docs/licenses/README.md)）。

`build/` の `snowshell-lite.exe`、`gpu-check.exe`、`cpu/` を同じ場所に置き、その隣に公式配布物の中身を次のように置く。

- `engines/waifu2x/` ← [waifu2x-ncnn-vulkan 20250915](https://github.com/nihui/waifu2x-ncnn-vulkan/releases/tag/20250915)（ZIPのSHA-256: `7425be94b94e4c8f37a1e433ac0e0100c43790e2c37418f4b65d8235adfbdc87`）
- `engines/realcugan/` ← [realcugan-ncnn-vulkan 20220728](https://github.com/nihui/realcugan-ncnn-vulkan/releases/tag/20220728)（ZIPのSHA-256: `c6e08d46c11704b1e3a1ada9ddd591cb5005f52f132136c8633ba25def400e01`）
- `engines/realcugan/models-nose-animesharpv4/` ← `tools/animesharpv4.py` の出力（[手順とSHA-256](docs/animesharpv4.md)）
- `engines/cutout-ggml/`、`engines/cutout-models/` ← [docs/cutout.md](docs/cutout.md)
- `engines/realesrgan/` ← [Real-ESRGAN v0.2.5.0](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0) の `realesrgan-ncnn-vulkan-20220424-windows.zip` から、exe・`models`（ZIPのSHA-256: `abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d`）
- `cpu/` ← CPU処理用。`build/cpu/` の中身に、次の公式配布物のexeを足す。モデルは `engines/` のものを使う
  - `waifu2x-ncnn-vulkan.exe` ← [waifu2x-ncnn-vulkan 20220728](https://github.com/nihui/waifu2x-ncnn-vulkan/releases/tag/20220728)（ZIPのSHA-256: `3f60ba0b26763c602cb75178c2051bf0c46f3cc9d13975a052a902773988a34b`）。20250915はCPU処理で異常終了するため
  - `realcugan-ncnn-vulkan.exe` ← 上と同じ realcugan-ncnn-vulkan 20220728

公式配布物に付いている `vcomp140.dll` は置かない（`package.sh` もZIPから除く）。上の「動作要件」の再頒布可能パッケージのものを使う。

`build/cpu/` の `realesrgan-cpu.exe` は、公式のReal-ESRGANにないCPU処理を [ncnn](https://github.com/Tencent/ncnn)（BSD-3-Clause）で行うもの。`vulkan-1.dll` は「GPUは0個」と答えるだけの代用品で、Vulkanが入っていないPCでも上の2つのexeを起動させる。`libomp.dll` はllvm-mingwの付属品（Apache-2.0 with LLVM Exceptions）。
