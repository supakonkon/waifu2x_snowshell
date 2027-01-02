// WebPとAVIFへの変換、透過のマスク作り、音源の監査を、A:\（NASからも見えるRAMディスク）を通してNASの worker-python に頼む。
// 受け渡しの決まりは、変換が issue #5、透過が docs/cutout.md、音源の監査が docs/audio.md。
#pragma once
#include <functional>
#include <string>
#include <vector>
#include "Image.h"

struct Cancelled {};

// NASでできないので、PCでする。shownは画面に出す理由（後に「このPCで保存します」などが続く）、detailはその詳細。
struct NasUnavailable { std::wstring shown, detail; bool rest, cutout = false; };   // restは、残りの画像もPCにすること

// 一括処理の間だけ引き継ぐ状態
struct Nas {
    bool told = false;                 // 透過に使った装置を画面に出した
    bool off = false;                  // 残りの画像をPCで変換する
    std::wstring detail;               // そうした理由
    std::vector<std::wstring> left;    // 取り消したあと、まだ残っているかもしれない依頼のフォルダー
    unsigned answer = 15000, finish = 300000;   // 返事と完了を待つ時間（ミリ秒）。変えるのはテストだけ
    std::function<void(const NasUnavailable&)> switched;   // PCに切り替えるたびに呼ぶ
};

bool NasCan(Format format);   // NASに頼める形式か
// 引数と戻り値はSaveFinalと同じ。NASを使えなければNasUnavailable、中止はCancelled、保存先の失敗はImageErrorを投げる。
Saved NasSave(Nas& nas, const std::wstring& in, const std::wstring& out, Size size, Format format, const std::wstring& source, const std::atomic<bool>& cancel);
struct Masked { bool cpu; std::wstring note; };   // cpuは、NASのGPUで動かずCPUで処理したこと。noteはその理由
// 前景ほど白いマスクを、NASに作らせてmaskに書く。modelはモデルのファイル名。失敗したときの扱いはNasSaveと同じ。
Masked NasMask(Nas& nas, const std::wstring& png, const std::wstring& mask, Size size, const std::wstring& model, const std::atomic<bool>& cancel);
struct Audited { std::string json; std::vector<BYTE> features; };   // 結果と、比較のときに音源の代わりに渡すデータ
struct AuditFailed { std::wstring message; };   // NASは動いているが、この音源は監査できない
// 音源を監査させる。A:\ にある音源は、写さずにそのまま読ませる。
Audited NasAudit(Nas& nas, const std::wstring& file, const std::atomic<bool>& cancel);
std::string NasCompare(Nas& nas, const std::vector<const std::vector<BYTE>*>& features, const std::atomic<bool>& cancel);
void NasCleanUp(Nas& nas);    // 取り消した依頼が消えるのを見届ける。ワーカーが消さなければ自分で消す
