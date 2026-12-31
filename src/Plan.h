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
    const wchar_t* pros;       // 一覧で見せる強みと弱み。根拠は docs/evidence/algorithms/
    const wchar_t* cons;
    const wchar_t* shortPros = nullptr;   // 設定欄に常に出す1行分（全角21字まで）。なければprosとconsをそのまま使う
    const wchar_t* shortCons = nullptr;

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
        {L"waifu2x　イラスト（cunet）", L"waifu2x", L"waifu2x", L"waifu2x-ncnn-vulkan.exe", L"models-cunet", w2x, 1,
            L"元の描写に忠実", L"階段とノイズも残す"},
        {L"waifu2x　イラスト・高速（upconv_7）", L"waifu2x-fast", L"waifu2x", L"waifu2x-ncnn-vulkan.exe", L"models-upconv_7_anime_style_art_rgb", w2x, 1,
            L"薄い線も残す。cunetより少し速い", L"階段とノイズも残す。強いノイズは細かい模様に変わる", nullptr, L"階段とノイズも残す。強いノイズは模様になる"},
        {L"waifu2x　写真（upconv_7）", L"waifu2x-photo", L"waifu2x", L"waifu2x-ncnn-vulkan.exe", L"models-upconv_7_photo", w2x, 1,
            L"写真向け。薄い線や細かい模様も残す。速い", L"階段とノイズも残す"},
        {L"Real-CUGAN　標準（se）", L"cugan", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-se",
            {{-1, L"控えめ（原画重視）"}, {0, L"なし"}, {1, L"弱"}, {2, L"中"}, {3, L"強"}}, 0,
            L"（ノイズ除去「控えめ」のとき）階段を直し、描写もある程度残る", L"（ノイズ除去「控えめ」のとき）強いノイズは染みになる", L"階段を直し、描写もある程度残る", L"強いノイズは染みになる"},
        {L"Real-CUGAN　Pro", L"cugan-pro", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-pro",
            {{-1, L"控えめ（原画重視）"}, {0, L"なし"}, {3, L"強"}}, 0,
            L"（ノイズ除去「控えめ」のとき）階段を直す。仕上がりは標準（se）に近い", L"（ノイズ除去「控えめ」のとき）強いノイズは染みになり、ごく薄い線は消える", L"階段を直す。仕上がりは標準（se）に近い", L"強いノイズは染みになり、ごく薄い線は消える"},
        {L"Real-CUGAN　nose", L"cugan-nose", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-nose", {{0, L"なし"}}, 0,
            L"階段もノイズも消す", L"ごく薄い線や細かい模様も消え、色味が少し変わる", nullptr, L"ごく薄い線と細かい模様が消え、色味も変わる"},
        {L"Real-ESRGAN　イラスト（x4plus-anime）", L"esrgan-anime", L"realesrgan", L"realesrgan-ncnn-vulkan.exe", L"realesrgan-x4plus-anime", {{0, L"調整なし"}}, 0,
            L"階段もノイズも消す", L"薄い線まで消える。遅い"},
        {L"Real-ESRGAN　イラスト・高速（animevideov3）", L"esrgan-fast", L"realesrgan", L"realesrgan-ncnn-vulkan.exe", L"realesr-animevideov3", {{0, L"調整なし"}}, 0,
            L"階段を直す。Real-ESRGANの中では速い", L"強いノイズは粒になって残り、ごく薄い線は消える", nullptr, L"強いノイズは粒で残り、ごく薄い線は消える"},
        {L"Real-ESRGAN　写真（x4plus）", L"esrgan-photo", L"realesrgan", L"realesrgan-ncnn-vulkan.exe", L"realesrgan-x4plus", {{0, L"調整なし"}}, 0,
            L"写真向け。ノイズを消し、質感をはっきりさせる", L"とても遅い。階段が少し残り、ごく薄い線は消える", L"写真向け。ノイズを消し、質感をはっきり出す", L"とても遅い。階段が少し残り、淡い線は消える"},
        // 設定は添字で保存しているので、追加は末尾に。モデルはtools/animesharpv4.pyで変換したもの
        {L"AnimeSharpV4　イラスト（薄い継ぎ目あり）", L"animesharpv4", L"realcugan", L"realcugan-ncnn-vulkan.exe", L"models-nose-animesharpv4", {{0, L"なし"}}, 0,
            L"階段を直し、薄い線も残す", L"平らな面に粒が出る。とても遅い。薄い継ぎ目が出ることがある。階段状のくっきりした線は白く抜けることがある", nullptr, L"粒や継ぎ目、線の白抜けが出る。とても遅い"},
    };
    return list;
}

// 透過のモデル。GGUF形式はvision.cppの公式の実行ファイル、ONNX形式は自作のcutout-onnx.exeで動かす。
// NASのworker-pythonも、同じファイル名でモデルを探す。
struct Cutter {
    const wchar_t* label;      // モデル名（用途）
    const wchar_t* tag;        // 出力ファイル名に付ける
    const wchar_t* model;      // engines\cutout-models\ 以下のファイル名
    const wchar_t* pros;
    const wchar_t* cons;
    bool onnx() const { const std::wstring m = model; return m.size() > 5 && m.substr(m.size() - 5) == L".onnx"; }
};

// 強みと弱みは、イラスト2枚と写真1枚で比べた結果。設定は添字で保存しているので、追加は末尾に。
inline const std::vector<Cutter>& Cutters() {
    static const std::vector<Cutter> list = {
        {L"ToonOut（イラスト）", L"toonout", L"BiRefNet-ToonOut-F16.gguf", L"髪も帯も残す", L"花火や窓枠など、背景の一部も残る"},
        {L"BiRefNet（汎用）", L"birefnet", L"BiRefNet-F16.gguf", L"イラストも写真も髪まで残す", L"手持ちの花火は消える"},
        {L"BiRefNet-lite（汎用・軽量）", L"birefnet-lite", L"BiRefNet-lite-F16.gguf", L"軽い。写真の髪がきれい", L"暗い背景に重なる帯が欠けた"},
        {L"RMBG-2.0（汎用・非商用のみ）", L"rmbg2", L"RMBG-2.0-F16.gguf", L"人物と手持ちの花火を残し、余計な物は少ない", L"商用には使えない"},
        {L"BEN3（汎用）", L"ben3", L"ben3.onnx", L"人物と手持ちの花火を残す", L"足元の物など、背景の一部も残る"},
    };
    return list;
}

struct Size { unsigned w = 0, h = 0; bool operator==(const Size& o) const { return w == o.w && h == o.h; } };
struct Pass { int scale, noise; };
enum { ByScale, ByLongEdge, ByShortEdge, ByMegapixel };   // 設定ファイルにこの番号で保存している
struct Target { int by = ByScale; double value = 2.0; };

inline Size TargetSize(Size in, Target t) {
    const double f = t.by == ByScale ? t.value : t.by == ByMegapixel ? std::sqrt(t.value * 1048576 / ((double)in.w * in.h)) :   // 1MPは1024×1024
        t.value / (t.by == ByLongEdge ? std::max(in.w, in.h) : std::min(in.w, in.h));
    // 極端に細長いと32bitを超えるので上限で止める。この大きさはUpscale()が断る
    auto edge = [f](unsigned v) { return (unsigned)std::min(4294967295.0, std::max(1.0, std::floor(v * f + 0.5))); };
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
