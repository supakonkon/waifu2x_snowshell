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
    std::wstring gpu;   // 空なら自動、"-1"ならCPU
    Target target;
};
struct Job {
    std::wstring input;
    std::wstring outputFolder;   // 空なら入力と同じ場所
};
struct Cancelled {};
enum class GpuKind { Discrete, Integrated, Other, Software };   // 自動で選ぶときの優先順。SoftwareはGPUとみなさない
struct Gpu { std::wstring id, name; GpuKind kind = GpuKind::Other; };

// 一括処理の間だけ引き継ぐ状態
struct Batch {
    size_t tileStep = 0;     // GPUのメモリが足りず分割を細かくしたら、次の画像も同じ細かさで始める
    bool chosen = false;
    Gpu gpu;                 // 使うGPU。idが空ならCPU
    std::wstring reason;     // GPUを使えずCPUにした理由。CPUを指定されたときは空
    std::function<void(const std::wstring&)> device;   // 使う装置が決まるか変わるたびに呼ぶ
};
struct Result {
    std::wstring path;
    std::wstring device;   // 実際に使った装置。GPU名か「CPU」
    std::wstring note;     // 分割の縮小やCPUへの切り替えとその理由。なければ空
    bool cpu = false;
};

std::wstring AppFolder();
std::wstring EnginePath(const Algorithm& a, bool cpu);
std::vector<Gpu> ListGpus(const Algorithm& a = Algorithms()[0]);   // aのエンジンから見えるGPU。番号はそのエンジンの指定に使える
const Gpu* PickGpu(const std::vector<Gpu>& gpus);   // 自動で使うGPU。なければnullptr
// 失敗はImageError、中止はCancelledを投げる。元画像と既存ファイルは変更しない。
Result Upscale(const Job& job, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(const std::wstring&)>& status);
