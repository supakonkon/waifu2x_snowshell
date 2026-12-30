# 確認の記録

`kit/gtx1050ti.txt` は実機の結果。ほかはすべてWine 11.0とソフトウェアVulkan（lavapipe）でのもので、そこに出る「GTX 1050 Ti」は `tests/fakegpu.c` が付けた名前。

画像は、プログラムで描いた図とその拡大結果、Wineの画面だけを置く。利用条件のはっきりしない絵や写真と、それが写った画面写真は載せない。

- `tests/`: 配布ZIPの中身に対する `tests/run.sh` の出力。`summary.txt` が一覧。`kit` は終了コード2（案内を出して終わる）が正しい。`nas` はテストの中でNASのふりをしたもの、`worker` は本物の `worker-python` 1.11の `worker.py` を、公式のPythonイメージの中身とlibavif-binで動かしたもの。`nas-scenes.txt` は、同じワーカーを途中で止めるなどした通しの記録（作業フォルダーと所有者の名前、ワーカーを止めたときのシェルの表示は略した）。変換中に `A:` を外した場面だけは、アプリから消せないので、終わった依頼が1件残る。これは24時間たつとワーカーが消す
- `algorithms/`: アルゴリズムの強みと弱みを調べた比較。元の図 `input.png` は `make.py` で作る。`animesharpv4-onnx.png` は、AnimeSharpV4で線が白く抜ける様子を、変換前のONNXなどで見比べたもの。写真での比較は画像を載せていない
- `gui/`: 作り直した画面（#3）に、MPでの指定（#1）、保存先（#4）、変換する場所（#6）を足したもの。中の図は `gui/make.py` で描いたもの。文字はYu Gothic UIの代わりにNoto Sans CJK JPで出ている
  - `default.png`: 既定の大きさ（1040×648）で処理中。`worker.py` 1.11で変換しながら、次の画像を拡大している
  - `min.png`: 最小の大きさ（800×560）。CPUへの切り替えと失敗があったとき
  - `nas-silent.png`: 最小の大きさで、ワーカーを止めたままNASを選んだとき
  - `dpi150.png`: 表示倍率150%で、アルゴリズムの一覧を開いたところ。一番長い名前を選んでいる。保存先は `A:\`
  - `empty.png`: 空の一覧
  - `saved-to-a.png`: `A:\` に保存した後。1枚ずつ入れた同名の画像2枚と、フォルダーごと入れた2枚
  - `no-a-drive.png`: `A:\` がないときに「拡大開始」を押したところ。Windowsでは、理由の英語の部分は日本語で出る。×印はWineの標準アイコン（LGPL-2.1以降）
  - `algorithms.png`: 10種類の名前と、欄の下に出る強みと弱み
- `kit/`: `gpu-check.exe` の結果。`gtx1050ti.txt` はGTX 1050 TiのWindows PCでのもの。`gpu-ok.txt` は正常、`gpu-failure.txt` はGPU処理が毎回失敗、`no-vulkan-dll.txt` はvulkan-1.dllなし、`failure-trace.txt` はAnimeSharpV4のモデルを抜いて失敗させたもの、`alone.png` はexeだけで起動したもの。`window.png` と `alone.png` の文字が□なのは、Wineに日本語のシステムフォントがないため。ダイアログの絵はWineの標準アイコン（LGPL-2.1以降）
- `animesharpv4/seams.png`: 継ぎ目の比較（[説明](../animesharpv4.md)）
