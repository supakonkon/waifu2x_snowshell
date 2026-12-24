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
struct Gpu { std::wstring id, name; };

std::wstring AppFolder();
std::wstring EnginePath(const Algorithm& a);
std::vector<Gpu> ListGpus();   // エンジンから見えるGPU。番号はエンジンの指定にそのまま使える
// tileStepは一括処理の間だけ引き継ぐ。GPUのメモリが足りず分割を細かくしたら、次の画像も同じ細かさで始める。
// 成功時は保存先を返す。失敗はImageError、中止はCancelledを投げる。元画像と既存ファイルは変更しない。
std::wstring Upscale(const Job& job, const Settings& s, const std::atomic<bool>& cancel, size_t& tileStep,
    const std::function<void(const std::wstring&)>& status);
