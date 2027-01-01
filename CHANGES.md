# waifu2x_snowshell からの変更点

派生元: [YukihoAA/waifu2x_snowshell](https://github.com/YukihoAA/waifu2x_snowshell) `a204b97`

静止画をドロップし、倍率か長辺・短辺・総画素数（MP）で拡大するか、背景を透過する用途だけに絞った。画面と処理はほぼ書き直している。

## 追加

- 倍率（1〜16倍、小数可）、長辺・短辺px、総画素数（0.1〜256MP、1MPは1024×1024）でのサイズ指定、開始前の出力サイズ表示
- 必要な最小倍率で拡大し、余りを縮小する処理。2回目以降の拡大ではノイズ除去を掛けない
- 左に画像の一覧、右に処理の順に並べた設定（拡大・大きさ・保存）の画面。画像ごとの進み具合と、保存した形式とサイズの表示
- 拡大と保存を並行して進める。WebPとAVIFへの変換は、`A:\` を通してNASの `worker-python` に任せることもでき、使えないときは理由を出してPCで変換する
- 背景の透過。「拡大」と並ぶタブで、5つのモデルから選ぶ。このPC（GPUを使い、動かなければCPU）でも、NASの `worker-python` 1.12以降（同じく、GPUを使い、動かなければCPU）でも実行できる（[詳細](docs/cutout.md)）
- 保存先に `A:\` を選べる。書き込めないときは拡大を始めない
- 可逆WebPの読み書き（libwebpを同梱。Windowsの拡張機能は不要）
- 4:4:4・10bitのAVIFの保存、AVIFと可逆WebPの小さい方を残す保存、AVIFの読み込み（libavifとlibaomを同梱。Windowsの拡張機能は不要）
- アルゴリズムごとの強みと弱みの表示
- GPUを使い、使えないときはCPUに切り替える処理（装置を選ぶ欄はない）。使っている装置と切り替えた理由の表示
- AnimeSharpV4。変換したモデルを公式のReal-CUGANエンジンで動かす。重みはgitに入れず、配布ZIPにだけ入れる
- 全アルゴリズムのCPU処理。waifu2xは旧版の公式エンジン、Real-ESRGANは自作の `realesrgan-cpu.exe` を使う
- GPUの失敗や真っ黒な出力の検出と、分割を細かくしての再試行。最後はCPUで処理する。一時的な失敗なら次の画像でGPUに戻る
- EXIFの向きの反映、ICCプロファイルの引き継ぎ
- 分割した透明画像で公式エンジンのCPU処理が落ちる不具合の回避
- 実エンジンを使う処理テストと、実機で確かめるための `gpu-check.exe`

## 引き継いだもの

- 一時ファイルに書き、検査後に確定する保存方法。既存ファイルは上書きしない
- 終了コードに加え、Vulkanのエラー出力も見る失敗検知

## 削除

- waifu2x-caffe、waifu2x-converter-cpp
- 日本語以外の表示、デバッグコンソール
- Visual Studioのプロジェクトと署名用ワークフロー（ビルドはllvm-mingwの `build.sh`）

## 未確認

- 透過のうち、実機のWindowsとGTX 1050 Tiで確かめたのは、BiRefNet-liteがGPUで動くことと、ToonOutがGPUでは動かないことだけ。画面からの操作、残りの3モデルのGPU処理、NASでの透過は、Wineと開発環境での確認にとどまる
- 実機のWindowsで確かめたのは、GTX 1050 Tiでの `gpu-check.exe`（全アルゴリズムのGPUとCPU処理。[結果](docs/evidence/kit/gtx1050ti.txt)）だけ。新しい画面、AVIFの読み書き、短辺とMPの指定、`A:\` への保存、NASでの変換、途中でGPUを失う場合、複数のGPUは、Wineとソフトウェアで再現したVulkanでの確認にとどまる
- NASでの変換は、`worker-python` 1.11の中身を開発用の仮想マシンで動かして確かめた。実際のNASと、SMB経由の `A:\` では確かめていない
- IrfanViewでAVIFの出力を開けるか
- 片方の辺が64px以下の細長い画像を分割すると、Real-CUGANの標準とProのエンジンが落ちる（公式エンジンの不具合。未対応）
