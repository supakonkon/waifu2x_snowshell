#include <string>
// アルゴリズム定義と、倍率計画。Windows非依存。
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

struct Noise { int level; const wchar_t* label; };

struct Algorithm {
    const wchar_t* label;
    const wchar_t* tag;        // 出力ファイル名に付ける
    const wchar_t* engine;     // engines\ 以下のフォルダー名
    const wchar_t* exe;
    const wchar_t* model;      // モデル名。Real-ESRGANだけは -n、他は -m で渡す
    std::vector<Noise> noises;
    int defaultNoise;          // noises の添字

    // 指定ノイズ除去でモデルが存在する倍率（昇順）
    std::vector<int> scales(int noise) const {
        const std::wstring m = model;
        if (m == L"realesr-animevideov3") return {2, 3, 4};
        if (m == L"realesrgan-x4plus" || m == L"realesrgan-x4plus-anime") return {4};
        if (m == L"models-cunet") return noise >= 0 ? std::vector<int>{1, 2} : std::vector<int>{2};
        if (m == L"models-se")    return noise == 1 || noise == 2 ? std::vector<int>{2} : std::vector<int>{2, 3, 4};
        if (m == L"models-pro")   return {2, 3};
        return {2};
    }
    // 2段目以降で使う、追加のノイズ除去をしない設定
    bool esrgan() const { return std::wstring(engine) == L"realesrgan"; }
    int neutral(int noise) const {
        return noises.size() == 1 ? noises[0].level : (noise == 0 && std::wstring(engine) == L"realcugan") ? 0 : -1;
    }
};

inline const std::vector<Algorithm>& Algorithms() {
    static const std::vector<Noise> w2x = {{-1, L"なし"}, {0, L"弱"}, {1, L"中"}, {2, L"強"}, {3, L"最強"}};
    static const std::vector<Algorithm> list = {
        {L"waifu2x　イラスト（cunet）", L"waifu2x", L"waifu2x", L"waifu2x-ncnn-vulkan.exe", L"models-cunet", w2x, 1},
        {L"waifu2x　イラスト・高速（upconv_7）", L"waifu2x-fast", L"waifu2x", L"waifu2x-ncnn-vulkan.exe", L"models-upconv_7_anime_style_art_rgb", w2x, 1},
        {L"waifu2x　写真（upconv_7）", L"waifu2x-photo", L"waifu2x", L"waifu2x-ncnn-vulkan.exe", L"models-upconv_7_photo", w2x, 1},
        {L"Real-CUGAN　標準（se）", L"cugan", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-se",
            {{-1, L"控えめ（原画重視）"}, {0, L"なし"}, {1, L"弱"}, {2, L"中"}, {3, L"強"}}, 0},
        {L"Real-CUGAN　Pro", L"cugan-pro", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-pro",
            {{-1, L"控えめ（原画重視）"}, {0, L"なし"}, {3, L"強"}}, 0},
        {L"Real-CUGAN　nose", L"cugan-nose", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-nose", {{0, L"なし"}}, 0},
        {L"Real-ESRGAN　イラスト（x4plus-anime）", L"esrgan-anime", L"realesrgan", L"realesrgan-ncnn-vulkan.exe", L"realesrgan-x4plus-anime", {{0, L"調整なし"}}, 0},
        {L"Real-ESRGAN　イラスト・高速（animevideov3）", L"esrgan-fast", L"realesrgan", L"realesrgan-ncnn-vulkan.exe", L"realesr-animevideov3", {{0, L"調整なし"}}, 0},
        {L"Real-ESRGAN　写真（x4plus）", L"esrgan-photo", L"realesrgan", L"realesrgan-ncnn-vulkan.exe", L"realesrgan-x4plus", {{0, L"調整なし"}}, 0},
        // 設定は添字で保存しているので、追加は末尾に。モデルはtools/animesharpv4.pyで変換したもの
        {L"AnimeSharpV4　イラスト（薄い継ぎ目あり）", L"animesharpv4", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-nose-animesharpv4", {{0, L"なし"}}, 0},
    };
    return list;
}

struct Size { unsigned w = 0, h = 0; bool operator==(const Size& o) const { return w == o.w && h == o.h; } };
struct Pass { int scale, noise; };
struct Target { bool longEdge = false; double value = 2.0; };

inline Size TargetSize(Size in, Target t) {
    const double f = t.longEdge ? t.value / std::max(in.w, in.h) : t.value;
    auto edge = [f](unsigned v) { return (unsigned)std::max(1.0, std::floor(v * f + 0.5)); };
    return {edge(in.w), edge(in.h)};
}

// 目標以上になる最小の拡大を選ぶ。余りは最後に縮小する。
inline std::vector<Pass> PlanPasses(const Algorithm& a, int noise, Size in, Size out) {
    std::vector<Pass> passes;
    double need = std::max((double)out.w / in.w, (double)out.h / in.h);
    do {
        const auto scales = a.scales(noise);
        int pick = scales.back();
        for (int s : scales) if (s >= need - 1e-9) { pick = s; break; }
        passes.push_back({pick, noise});
        need /= pick;
        noise = a.neutral(noise);
    } while (need > 1 + 1e-9);
    return passes;
}
