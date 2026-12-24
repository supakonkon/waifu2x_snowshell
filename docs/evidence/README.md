# 確認の記録

Wine 11.0とソフトウェアVulkan（lavapipe）での結果。「GTX 1050 Ti」は `tests/fakegpu.c` が付けた名前で、実機ではない。

- `tests/`: 配布ZIPの中身に対する `tests/run.sh` の出力。`summary.txt` が一覧
- `gui/`: 画面。auto=GPUあり、lost=途中でGPUが消えた、nodll=vulkan-1.dllなし、two=GPU 2台と中止
- `kit/`: `gpu-check.exe` の結果。`window.png` の文字が□なのは、Wineに日本語のシステムフォントがないため
- `animesharpv4/`: 比較画像
