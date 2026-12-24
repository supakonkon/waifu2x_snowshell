# Snowshell Lite

[waifu2x_snowshell](https://github.com/YukihoAA/waifu2x_snowshell)（MIT、`a204b97`）からの派生。静止画の拡大だけを行うWindows 10/11用GUI。通信はしない。

1. 画像かフォルダーをウィンドウへドロップ
2. アルゴリズムとノイズ除去を選ぶ
3. 倍率か長辺を指定して「拡大開始」

画像は元と同じ場所に `名前_アルゴリズム_x2.png` の形で保存し、既存ファイルは上書きしない。フォルダーは構造を保って `フォルダー名_upscaled` に保存する。

## 動作

- 目標以上になる最小の倍率で拡大し、余りは縮小して指定サイズに合わせる。複数回拡大するときの2回目以降はノイズ除去を掛けない。
- エンジンが真っ黒な画像を返したら、CPUで一度だけ再試行する。
- EXIFの向きは画素に反映する。RGB画像のICCプロファイルは引き継ぐ。その他のメタデータは引き継がない。
- 透明部分のある画像は、JPEGを選んでもPNGで保存する。
- WebPの読み込みには、Windowsの「WebP画像拡張機能」が必要。

## ビルド

[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) の `bin` をPATHに入れて `./build.sh`。`./build.sh test` で `build/test.exe` も作る。

実行ファイルの隣に、公式配布物の中身を次のように置く。

- `engines/waifu2x/` ← [waifu2x-ncnn-vulkan 20250915](https://github.com/nihui/waifu2x-ncnn-vulkan/releases/tag/20250915)（ZIPのSHA-256: `7425be94b94e4c8f37a1e433ac0e0100c43790e2c37418f4b65d8235adfbdc87`）
- `engines/realcugan/` ← [realcugan-ncnn-vulkan 20220728](https://github.com/nihui/realcugan-ncnn-vulkan/releases/tag/20220728)（ZIPのSHA-256: `c6e08d46c11704b1e3a1ada9ddd591cb5005f52f132136c8633ba25def400e01`）
