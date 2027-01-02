#pragma once
#include <atomic>
#include <functional>
#include <string>
#include "Image.h"

struct Settings {
    size_t algorithm = 0;
    int noise = 0;
    bool tta = false;
    Format format = Format::Png;
    bool cpu = false;       // 初めからCPUで処理する。実機確認とテスト用で、画面からは選べない
    Target target;
    std::wstring place;     // 保存先のドライブ（"A:"）。空なら元画像と同じ場所
};
struct Job {
    std::wstring input;
    std::wstring folder;   // 入れたフォルダー。inputはこの中にある。1枚ずつ入れた画像なら空
};
struct Cancelled {};
enum class GpuKind { Discrete, Integrated, Other, Software };   // 選ぶときの優先順。SoftwareはGPUとみなさない
struct Gpu { std::wstring id, name; GpuKind kind = GpuKind::Other; };

// 一括処理の間だけ引き継ぐ状態
struct Batch {
    size_t tileStep = 0;     // GPUのメモリが足りず分割を細かくしたら、次の画像も同じ細かさで始める
    bool chosen = false;
    Gpu gpu;                 // 使うGPU。idが空ならCPU
    std::wstring reason;     // GPUを使えずCPUにした理由。CPUを指定されたときは空
    unsigned misses = 0;     // GPUは一覧にあるのに見本も失敗した画像が、続いた枚数
    bool detour = false;     // 直前の画像だけCPUで処理した
    std::function<void(const std::wstring&, bool)> device;   // 使う装置が決まるか変わるたびに呼ぶ。1行目が画面に出す分で、あれば2行目が詳細。2つ目は、GPUのはずがCPUになったこと
};
struct Result {
    std::wstring path;
    std::wstring device;   // 実際に使った装置。GPU名か「CPU」
    std::wstring note;     // 分割の縮小やCPUへの切り替えとその理由。なければ空
    std::wstring saved;    // 保存した形式とサイズ。小さい方を選んだときは、（）の中にもう一方のサイズなど
    bool cpu = false;
};

std::wstring AppFolder();
std::wstring EnginePath(const Algorithm& a, bool cpu);
// aのエンジンから見えるGPU。番号はそのエンジンの指定に使える。cancelが立つとCancelledを投げる。
std::vector<Gpu> ListGpus(const Algorithm& a, const std::atomic<bool>& cancel);
std::vector<Gpu> ListGpus();   // 既定のエンジンから見えるGPU
const Gpu* PickGpu(const std::vector<Gpu>& gpus);   // 使うGPU。なければnullptr
void CheckWritable(const std::wstring& folder);   // 書き込めなければImageErrorを投げる
// 失敗はImageError、中止はCancelledを投げる。元画像と既存ファイルは変更しない。
Result Upscale(const Job& job, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(const std::wstring&)>& status);
