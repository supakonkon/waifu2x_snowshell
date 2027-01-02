// 実機確認。ダブルクリックすると全アルゴリズムを本体と同じUpscale()で動かし、結果を隣の「gpu-check-result.txt」に書く。
#include <cstdio>
#include <objbase.h>
#include "Upscale.h"

namespace {
HANDLE file = INVALID_HANDLE_VALUE;

// 画面とファイルの両方に出す。途中で止まってもそこまでの結果が残るよう、1行ずつ書く。
void Line(const std::wstring& s) {
    std::string text(s.size() * 3 + 1, 0);
    text.resize(WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &text[0], (int)text.size(), nullptr, nullptr));
    text += "\r\n";
    DWORD n;
    WriteFile(file, text.data(), (DWORD)text.size(), &n, nullptr);
    if (!WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), (s + L"\n").c_str(), (DWORD)s.size() + 1, &n, nullptr)) printf("%s", text.c_str());
    fflush(stdout);
}

// エラー文に混じったパスを消す（ユーザー名を結果に残さない）。「X:\」から引用符か行末までを落とす。
std::wstring WithoutPaths(std::wstring s) {
    for (size_t i = 0; i + 2 < s.size(); ++i)
        if (iswalpha(s[i]) && s[i + 1] == L':' && (s[i + 2] == L'\\' || s[i + 2] == L'/')) {
            const size_t end = s.find_first_of(L"\"\n）", i);
            s.replace(i, end == std::wstring::npos ? std::wstring::npos : end - i, L"（パス）");
        }
    return s;
}

// グラデーションの上に線と細かい模様を描いた画像
void MakeImage(const std::wstring& path, Size size) {
    std::vector<BYTE> p((size_t)size.w * size.h * 4, 255);
    unsigned noise = 1;
    for (unsigned y = 0; y < size.h; ++y)
        for (unsigned x = 0; x < size.w; ++x) {
            BYTE* q = &p[((size_t)y * size.w + x) * 4];
            const int dx = (int)(x % 240) - 120, dy = (int)(y % 240) - 120, r = dx * dx + dy * dy;
            noise = noise * 1103515245 + 12345;
            const int grain = (int)(noise >> 16 & 7);
            int c[3] = {220 - (int)(60 * x / size.w) - grain, 190 - (int)(70 * y / size.h) - grain, 150 + (int)(80 * x / size.w) - grain};
            if ((r > 90 * 90 && r < 94 * 94) || (x + y * 2) % 173 < 3) c[0] = c[1] = c[2] = 30;
            else if (r < 40 * 40) c[0] = 90, c[1] = 120, c[2] = 235;
            for (int k = 0; k < 3; ++k) q[k] = (BYTE)c[k];
        }
    WritePixels(path, size, p, false);
}

// 拡大結果を元の大きさに戻し、元画像との平均差を調べる。壊れた画像ならここが大きくなる。
double Difference(const std::wstring& original, const std::wstring& output, const std::wstring& scratch) {
    Size size, again;
    const auto a = ReadPixels(original, size);
    SaveFinal(output, scratch, size, Format::Png, original);
    const auto b = ReadPixels(scratch, again);
    double sum = 0;
    for (size_t i = 0; i < a.size(); ++i) if (i % 4 != 3) sum += std::abs(a[i] - b[i]);
    return sum / ((double)size.w * size.h * 3);
}

std::wstring Fixed(double v) { wchar_t s[32]; swprintf(s, 32, L"%.1f", v); return s; }

struct Folder {   // 自分で作った画像だけを入れ、終わったら消す
    std::wstring path = AppFolder() + L"\\gpu-check-work";
    Folder() { Clear(); CreateDirectoryW(path.c_str(), nullptr); }
    ~Folder() { Clear(); }
    void Clear() {
        for (const wchar_t* pattern : {L"\\large*.png", L"\\small*.png", L"\\back.png"}) {
            WIN32_FIND_DATAW d;
            HANDLE find = FindFirstFileW((path + pattern).c_str(), &d);
            if (find == INVALID_HANDLE_VALUE) continue;
            do DeleteFileW((path + L"\\" + d.cFileName).c_str()); while (FindNextFileW(find, &d));
            FindClose(find);
        }
        RemoveDirectoryW(path.c_str());
    }
};

struct Tally { unsigned good = 0, cpu = 0, bad = 0; };

void Measure(size_t algorithm, const std::wstring& gpu, const std::wstring& input, const Folder& folder, Tally& tally) {
    const Algorithm& a = Algorithms()[algorithm];
    Settings s;
    s.algorithm = algorithm;
    s.noise = a.noises[a.defaultNoise].level;
    s.gpu = gpu;
    Batch batch;
    const std::atomic<bool> cancel{false};
    std::wstring steps, last;
    auto trace = [&] { if (!steps.empty() && gpu != L"-1") Line(L"    経過 " + steps); };
    const ULONGLONG start = GetTickCount64();
    try {
        const Result r = Upscale({input, L""}, s, cancel, batch, [&](const std::wstring& t) {
            std::wstring step = t.substr(0, t.find(L"拡大中"));   // 「分割128で再試行」「CPU」など、切り替えの跡だけ残す
            if (!step.empty() && step.back() == L' ') step.pop_back();
            if (t.find(L"拡大中") != std::wstring::npos && !step.empty() && step != last) steps += (steps.empty() ? L"" : L" → ") + step;
            if (t.find(L"拡大中") != std::wstring::npos) last = step;
        });
        const double seconds = (GetTickCount64() - start) / 1000.0, difference = Difference(input, r.path, folder.path + L"\\back.png");
        const bool good = difference < 12, wanted = gpu == L"-1" || !r.cpu;
        ++(!good ? tally.bad : wanted ? tally.good : tally.cpu);
        Line(std::wstring(!good ? L"[異常] " : wanted ? L"[成功] " : L"[CPUに切替] ") + a.label);
        Line(L"    装置 " + r.device + L" / " + Fixed(seconds) + L" 秒 / 元画像との平均差 " + Fixed(difference) + (good ? L"" : L"（大きすぎるため画像が壊れている疑い）"));
        trace();
        if (!r.note.empty()) Line(L"    備考 " + WithoutPaths(r.note));
        DeleteFileW(r.path.c_str());
    } catch (const ImageError& e) {
        ++tally.bad;
        Line(std::wstring(L"[失敗] ") + a.label + L" / " + Fixed((GetTickCount64() - start) / 1000.0) + L" 秒");
        trace();
        Line(L"    " + WithoutPaths(e.message));
    }
}
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetConsoleTitleW(L"Snowshell Lite 実機確認");
    // ZIPの中から直接起動すると、このexeだけが一時フォルダーに取り出されて動く
    for (const Algorithm& a : Algorithms()) for (bool cpu : {false, true}) {
        if (GetFileAttributesW(EnginePath(a, cpu).c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MessageBoxW(nullptr, L"ZIPを右クリックして『すべて展開』してから実行してください。", L"Snowshell Lite 実機確認", MB_ICONERROR);
        return 2;
    }
    const std::wstring result = AppFolder() + L"\\gpu-check-result.txt";
    file = CreateFileW(result.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        MessageBoxW(nullptr, L"このフォルダーに書き込めません。\nデスクトップなどにZIPを展開してから実行してください。", L"Snowshell Lite 実機確認", MB_ICONERROR);
        return 2;
    }
    const Size large = argc > 1 ? Size{(unsigned)_wtoi(argv[1]), (unsigned)_wtoi(argv[1]) * 3 / 4} : Size{2000, 1500}, small = {200, 150};   // 引数は開発時の確認用
    Tally onGpu, onCpu;
    DWORD n;
    WriteFile(file, "\xEF\xBB\xBF", 3, &n, nullptr);
    Line(L"Snowshell Lite 実機確認");
    Line(L"終わるまでこの窓を閉じないでください。数分から数十分かかります。");
    Line(L"");
    try {
        Folder folder;
        const std::wstring big = folder.path + L"\\large.png", little = folder.path + L"\\small.png";
        MakeImage(big, large);
        MakeImage(little, small);

        const auto gpus = ListGpus();
        const Gpu* gpu = PickGpu(gpus);
        const wchar_t* kinds[] = {L"単体GPU", L"内蔵GPU", L"その他", L"ソフトウェア"};
        Line(L"■ 検出したGPU");
        for (const Gpu& g : gpus) Line(L"  " + g.id + L"： " + g.name + L"（" + kinds[(int)g.kind] + L"）");
        if (gpus.empty()) Line(L"  なし");
        Line(L"  自動で使う装置： " + (gpu ? gpu->name : std::wstring(L"CPU")));
        Line(L"");
        Line(L"■ 自動（" + std::to_wstring(large.w) + L"×" + std::to_wstring(large.h) + L" を2倍）");
        if (gpu) for (size_t i = 0; i < Algorithms().size(); ++i) Measure(i, L"", big, folder, onGpu);
        else Line(L"  使えるGPUがないため省略");
        Line(L"");
        Line(L"■ CPU指定（" + std::to_wstring(small.w) + L"×" + std::to_wstring(small.h) + L" を2倍）");
        for (size_t i = 0; i < Algorithms().size(); ++i) Measure(i, L"-1", little, folder, onCpu);
        Line(L"");
        Line(L"■ まとめ");
        if (gpu) Line(L"  GPU： 成功 " + std::to_wstring(onGpu.good) + L"、CPUに切替 " + std::to_wstring(onGpu.cpu) + L"、失敗・異常 " + std::to_wstring(onGpu.bad));
        Line(L"  CPU： 成功 " + std::to_wstring(onCpu.good) + L"、失敗・異常 " + std::to_wstring(onCpu.bad));
    } catch (const ImageError& e) {
        ++onCpu.bad;
        Line(L"確認を続けられません：" + WithoutPaths(e.message));
    }
    CloseHandle(file);
    if (argc > 1) return onGpu.bad + onCpu.bad != 0;
    MessageBoxW(nullptr, L"確認が終わりました。\n同じフォルダーの gpu-check-result.txt を送ってください。", L"Snowshell Lite 実機確認", MB_ICONINFORMATION);
    return 0;
}
