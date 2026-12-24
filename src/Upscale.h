#pragma once
#include <atomic>
#include <functional>
#include <string>
#include "Image.h"

struct Settings {
    size_t algorithm = 0;
    int noise = 0;
    bool tta = false, jpeg = false;
    Target target;
};
struct Job {
    std::wstring input;
    std::wstring outputFolder;   // 空なら入力と同じ場所
};
struct Cancelled {};

std::wstring AppFolder();
std::wstring EnginePath(const Algorithm& a);
// 成功時は保存先を返す。失敗はImageError、中止はCancelledを投げる。元画像と既存ファイルは変更しない。
std::wstring Upscale(const Job& job, const Settings& s, const std::atomic<bool>& cancel,
    const std::function<void(const std::wstring&)>& status);
