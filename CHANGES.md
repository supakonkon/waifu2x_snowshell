# waifu2x_snowshell からの変更点

派生元: [YukihoAA/waifu2x_snowshell](https://github.com/YukihoAA/waifu2x_snowshell) `a204b97`

静止画をドロップし、アルゴリズムを選び、倍率か長辺で拡大する用途だけに絞った。画面と処理はほぼ書き直している。

## 追加

- 倍率（1〜16倍、小数可）と長辺pxでのサイズ指定、開始前の出力サイズ表示
- 必要な最小倍率で拡大し、余りを縮小する処理。2回目以降の拡大ではノイズ除去を掛けない
- 真っ黒な出力の検出と、CPUでの1回だけの再試行
- EXIFの向きの反映、ICCプロファイルの引き継ぎ
- 実エンジンを使う処理テスト

## 引き継いだもの

- 一時ファイルに書き、検査後に確定する保存方法。既存ファイルは上書きしない
- 終了コードに加え、Vulkanのエラー出力も見る失敗検知

## 削除

- waifu2x-caffe、waifu2x-converter-cpp、Real-ESRGAN
- 日本語以外の表示、WebP出力、デバッグコンソール
- Visual Studioのプロジェクトと署名用ワークフロー（ビルドはllvm-mingwの `build.sh`）

## 未確認

- 実機のWindowsとGPUでの動作、画質、速度（確認はWineとソフトウェアVulkanで実施）
