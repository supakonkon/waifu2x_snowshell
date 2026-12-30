# 確認の記録

`kit/gtx1050ti.txt` は実機の結果。ほかはすべてWine 11.0とソフトウェアVulkan（lavapipe）でのもので、そこに出る「GTX 1050 Ti」は `tests/fakegpu.c` が付けた名前。

画像は、プログラムで描いた図とその拡大結果、Wineの画面だけを置く。利用条件のはっきりしない絵や写真と、それが写った画面写真は載せない。

- `tests/`: 配布ZIPの中身に対する `tests/run.sh` の出力。`summary.txt` が一覧。`kit` は終了コード2（案内を出して終わる）が正しい
- `algorithms/`: アルゴリズムの強みと弱みを調べた比較。元の図 `input.png` は `make.py` で作る。`animesharpv4-onnx.png` は、AnimeSharpV4で線が白く抜ける様子を、変換前のONNXなどで見比べたもの。写真での比較は画像を載せていない
- `kit/`: `gpu-check.exe` の結果。`gtx1050ti.txt` はGTX 1050 TiのWindows PCでのもの。`gpu-ok.txt` は正常、`gpu-failure.txt` はGPU処理が毎回失敗、`no-vulkan-dll.txt` はvulkan-1.dllなし、`failure-trace.txt` はAnimeSharpV4のモデルを抜いて失敗させたもの、`alone.png` はexeだけで起動したもの。`window.png` と `alone.png` の文字が□なのは、Wineに日本語のシステムフォントがないため。ダイアログの絵はWineの標準アイコン（LGPL-2.1以降）
- `animesharpv4/seams.png`: 継ぎ目の比較（[説明](../animesharpv4.md)）
