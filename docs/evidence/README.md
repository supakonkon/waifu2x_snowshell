# 確認の記録

`kit/gtx1050ti.txt` は実機の結果。ほかはすべてWine 11.0とソフトウェアVulkan（lavapipe）でのもので、そこに出る「GTX 1050 Ti」は `tests/fakegpu.c` が付けた名前。

- `tests/`: 配布ZIPの中身に対する `tests/run.sh` の出力。`summary.txt` が一覧。`kit` は終了コード2（案内を出して終わる）が正しい
- `gui/`: 画面。auto=GPUあり、lost=途中でGPUが消えた、nodll=vulkan-1.dllなし、two=GPU 2台と中止、min-*=最小ウィンドウ幅（flaky=1枚だけCPUにして次でGPUに戻る、lost=2枚続けて失敗し残りもCPU）、algorithms=アルゴリズムの一覧、tip-*=強みと弱みの表示、format-min=保存形式の一覧、short-min=短辺の指定、smaller-min=「小さい方」の結果、avif-input-min=AVIFの読み込みとHDRを断った表示、saving*=保存中とそこでの中止。auto、lost、nodll、two、min-*の5組は、短辺の欄を足す前の画面。min-*の下端に残る文字の切れ端は、Wineで窓を縮めたときの描画の残り。Wineは一覧の画像にマウスを重ねたときの説明を出さない
- `avif/look.png`: AVIFの画質の比較（[説明](../avif.md)）
- `kit/`: `gpu-check.exe` の結果。`gtx1050ti.txt` はGTX 1050 TiのWindows PCでのもの。`gpu-ok.txt` は正常、`gpu-failure.txt` はGPU処理が毎回失敗、`no-vulkan-dll.txt` はvulkan-1.dllなし、`failure-trace.txt` はAnimeSharpV4のモデルを抜いて失敗させたもの、`alone.png` はexeだけで起動したもの。`window.png` と `alone.png` の文字が□なのは、Wineに日本語のシステムフォントがないため
- `animesharpv4/`: 比較画像。`alpha.png` は透明ありの451×301を2倍にして緑に重ねたもので、上がGPU、下がCPU
