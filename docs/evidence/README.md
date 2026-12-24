# 確認の記録

Wine 11.0とソフトウェアVulkan（lavapipe）での結果。「GTX 1050 Ti」は `tests/fakegpu.c` が付けた名前で、実機ではない。

- `tests/`: 配布ZIPの中身に対する `tests/run.sh` の出力。`summary.txt` が一覧。`kit` は終了コード2（案内を出して終わる）が正しい
- `gui/`: 画面。auto=GPUあり、lost=途中でGPUが消えた、nodll=vulkan-1.dllなし、two=GPU 2台と中止、min-*=最小ウィンドウ幅（flaky=1枚だけCPUにして次でGPUに戻る、lost=2枚続けて失敗し残りもCPU）、algorithms=アルゴリズムの一覧
- `kit/`: `gpu-check.exe` の結果。`gpu-ok.txt` は正常、`gpu-failure.txt` はGPU処理が毎回失敗、`no-vulkan-dll.txt` はvulkan-1.dllなし、`failure-trace.txt` はAnimeSharpV4のモデルを抜いて失敗させたもの、`alone.png` はexeだけで起動したもの。`window.png` と `alone.png` の文字が□なのは、Wineに日本語のシステムフォントがないため
- `animesharpv4/`: 比較画像。`alpha.png` は透明ありの451×301を2倍にして緑に重ねたもので、上がGPU、下がCPU
