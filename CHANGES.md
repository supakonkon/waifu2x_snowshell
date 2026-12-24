# waifu2x_snowshell からの変更点

派生元: [YukihoAA/waifu2x_snowshell](https://github.com/YukihoAA/waifu2x_snowshell) `a204b97`

静止画をドロップし、アルゴリズムを選び、倍率か長辺で拡大する用途だけに絞った。画面と処理はほぼ書き直している。

## 追加

- 倍率（1〜16倍、小数可）と長辺pxでのサイズ指定、開始前の出力サイズ表示
- 必要な最小倍率で拡大し、余りを縮小する処理。2回目以降の拡大ではノイズ除去を掛けない
- 画像を並べる一覧と、画像ごとの進み具合の表示
- 可逆WebPの読み書き（libwebpを同梱。Windowsの拡張機能は不要）
- 処理装置の選択と、CPUとGPUの自動切り替え。使っている装置と切り替えた理由の表示
- 全アルゴリズムのCPU処理。waifu2xは旧版の公式エンジン、Real-ESRGANは自作の `realesrgan-cpu.exe` を使う
- GPUの失敗や真っ黒な出力の検出と、分割を細かくしての再試行。最後はCPUで処理する
- EXIFの向きの反映、ICCプロファイルの引き継ぎ
- 実エンジンを使う処理テスト

## 引き継いだもの

- 一時ファイルに書き、検査後に確定する保存方法。既存ファイルは上書きしない
- 終了コードに加え、Vulkanのエラー出力も見る失敗検知

## 削除

- waifu2x-caffe、waifu2x-converter-cpp
- 日本語以外の表示、デバッグコンソール
- Visual Studioのプロジェクトと署名用ワークフロー（ビルドはllvm-mingwの `build.sh`）

## 未確認

- 実機のWindowsとGPUでの動作、画質、速度（確認はWineとソフトウェアVulkanで実施）
