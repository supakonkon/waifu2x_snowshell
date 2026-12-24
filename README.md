# Snowshell Lite

[waifu2x_snowshell](https://github.com/YukihoAA/waifu2x_snowshell)（MIT、`a204b97`）からの派生。静止画の拡大だけを行うWindows 10/11用GUI。通信はしない。

1. 画像かフォルダーをウィンドウへドロップ
2. アルゴリズムとノイズ除去を選ぶ
3. 倍率か長辺を指定して「拡大開始」

画像は元と同じ場所に `名前_アルゴリズム_x2.png` の形で保存し、既存ファイルは上書きしない。フォルダーは構造を保って `フォルダー名_upscaled` に保存する。

アルゴリズムは waifu2x、Real-CUGAN、Real-ESRGAN。入力はPNG・JPEG・WebP・BMP・TIFF・GIF（先頭の1枚）、出力はPNG・可逆WebP・JPEG。

## 動作

- 目標以上になる最小の倍率で拡大し、余りは縮小して指定サイズに合わせる。複数回拡大するときの2回目以降はノイズ除去を掛けない。
- GPU処理に失敗したり真っ黒な画像が返ったりしたら、分割を128、64と細かくして再試行する。Real-CUGANだけは最後にCPUも試す。
- 処理装置はGPUごとに選べる。CPUを選べるのはReal-CUGANだけで、TTAは無効になる。
- EXIFの向きは画素に反映する。RGB画像とWebPのICCプロファイルは引き継ぐ。その他のメタデータは引き継がない。
- 透明部分のある画像は、JPEGを選んでもPNGで保存する。
- WebPの出力は1辺16383pxまで。アニメーションWebPは読めない。

## ビルド

[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) の `bin` をPATHに入れて `./build.sh`。libwebpはsubmoduleで、初回に自動で取得する。`./build.sh test` で `build/test.exe` も作る。

実行ファイルの隣に、公式配布物の中身を次のように置く。

- `engines/waifu2x/` ← [waifu2x-ncnn-vulkan 20250915](https://github.com/nihui/waifu2x-ncnn-vulkan/releases/tag/20250915)（ZIPのSHA-256: `7425be94b94e4c8f37a1e433ac0e0100c43790e2c37418f4b65d8235adfbdc87`）
- `engines/realcugan/` ← [realcugan-ncnn-vulkan 20220728](https://github.com/nihui/realcugan-ncnn-vulkan/releases/tag/20220728)（ZIPのSHA-256: `c6e08d46c11704b1e3a1ada9ddd591cb5005f52f132136c8633ba25def400e01`）
- `engines/realesrgan/` ← [Real-ESRGAN v0.2.5.0](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0) の `realesrgan-ncnn-vulkan-20220424-windows.zip` から、exe・`vcomp140.dll`・`models`（ZIPのSHA-256: `abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d`）
