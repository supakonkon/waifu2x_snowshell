// 透過の処理テスト。使い方： cutout-test.exe <finish|pc|nas|nas-cpu|old|silent|cancel> 画像... （engines入りの実行フォルダーに置く）
// finish: 切り抜きと仕上げの画素を調べる。エンジンは使わない。
// pc: 全モデルをこのPCのCPUで通し、GPUが使えないときの切り替えも見る。
// ほかは A:\ を見るワーカーが要る。nas: 1.12、nas-cpu: 1.12を環境変数 CUTOUT_GPU=0 で、old: 1.11以前、silent: なし、cancel: 1.12。
#include <cstdio>
#include <thread>
#include "Upscale.h"

int failures = 0;
void Print(const std::wstring& s) {
    char text[4096] = {};
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, text, sizeof(text) - 1, nullptr, nullptr);
    printf("%s\n", text);
}
void Expect(bool ok, const std::wstring& what) { failures += !ok; Print((ok ? L"ok   " : L"FAIL ") + what); }

void Run(const std::wstring& path, size_t cutter, Batch& batch, Format format, bool nas, const std::wstring& device, bool noted) {
    Settings s;
    s.cutout = true;
    s.cutter = cutter;
    s.cutOnNas = nas;
    s.format = format;
    const std::atomic<bool> never{false};
    const ULONGLONG begin = GetTickCount64();
    try {
        const Result r = Upscale({path, L""}, s, never, batch, [](const std::wstring&) {});
        Size size;
        const auto p = ReadPixels(r.path, size);
        size_t clear = 0, solid = 0, nearly = 0;
        for (size_t i = 3; i < p.size(); i += 4) clear += !p[i], solid += p[i] == 255, nearly += p[i] > 245 && p[i] < 255;
        const size_t least = p.size() / 4 / 50;
        Expect(size == ReadSize(path) && HasAlpha(r.path) && clear > least && solid > least && nearly < least && r.device == device && noted == !r.note.empty(),
            r.path + L" " + std::to_wstring((GetTickCount64() - begin) / 1000) + L"秒 透明" + std::to_wstring(clear * 400 / p.size()) + L"% 不透明" + std::to_wstring(solid * 400 / p.size()) + L"% " + r.saved + L" 装置=" + r.device + L" " + r.note);
    } catch (const ImageError& e) { Expect(false, e.message); }
}

// 左から右へ0～255のマスクで、1色の画像を切り抜く。下半分は、元から透明
void Finishes(const std::wstring& folder) {
    const Size size = {256, 64};
    std::vector<BYTE> image, mask;
    for (unsigned y = 0; y < size.h; ++y) for (unsigned x = 0; x < size.w; ++x) {
        for (const BYTE b : {50, 100, 200, y < 32 ? 255 : 0}) image.push_back(b);
        for (const unsigned b : {x, x, x, 255u}) mask.push_back((BYTE)b);
    }
    const std::wstring in = folder + L"\\~in.png", m = folder + L"\\~mask.png", out = folder + L"\\~out.png";
    WritePixels(in, size, image, true);
    WritePixels(m, size, mask, false);
    auto cut = [&](Finish f) { Size s; CutOut(in, m, out, f, RGB(0, 255, 64)); return ReadPixels(out, s); };
    auto at = [&](const std::vector<BYTE>& p, unsigned x, unsigned y) { return &p[(y * size.w + x) * 4]; };
    auto p = cut(Finish::Keep);
    Expect(at(p, 254, 8)[3] == 255 && at(p, 250, 8)[3] == 255 && at(p, 5, 8)[3] == 0 && at(p, 0, 8)[3] == 0, L"両端の半端な値が255と0に揃う");
    bool smooth = true;
    for (unsigned x = 1; x < 256; ++x) smooth = smooth && at(p, x, 8)[3] >= at(p, x - 1, 8)[3] && at(p, x, 8)[3] - at(p, x - 1, 8)[3] <= 2;
    Expect(smooth && at(p, 128, 8)[3] > 120 && at(p, 128, 8)[3] < 136, L"間は段差なくつながる");
    Expect(at(p, 254, 40)[3] == 0, L"元からの透明が残る");
    Expect(at(p, 254, 8)[0] == 50 && at(p, 254, 8)[1] == 100 && at(p, 254, 8)[2] == 200, L"不透明な画素の色は変わらない");
    p = cut(Finish::Hard);
    bool two = true;
    for (size_t i = 3; i < p.size(); i += 4) two = two && (p[i] == 0 || p[i] == 255);
    Expect(two && at(p, 100, 8)[3] == 0 && at(p, 160, 8)[3] == 255, L"完全透過は、透明と不透明だけになる");
    p = cut(Finish::Fill);
    Expect(!HasAlpha(out) && at(p, 0, 8)[0] == 64 && at(p, 0, 8)[1] == 255 && at(p, 0, 8)[2] == 0 && at(p, 254, 40)[1] == 255, L"塗りつぶしは、透明な所が指定の色になり、透明がなくなる");
    Expect(at(p, 254, 8)[2] == 200 && at(p, 128, 8)[2] > 60 && at(p, 128, 8)[2] < 140, L"塗りつぶしの縁は、色が混ざる");
    for (const auto& f : {in, m, out}) DeleteFileW(f.c_str());
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    const std::wstring mode = argv[1];
    if (mode == L"finish") Finishes(argv[2]);
    else if (mode == L"pc") {
        for (size_t c = 0; c < Cutters().size(); ++c)
            for (int i = 2; i < argc; ++i) { Batch batch; Run(argv[i], c, batch, i == 2 ? Format::Webp : Format::Png, false, L"CPU", true); }
        Batch batch;
        batch.chosen = true;
        batch.gpu = {L"0", L"存在しないGPU", GpuKind::Discrete};
        for (int i = 0; i < 2; ++i) Run(argv[2], 1, batch, Format::Jpeg, false, L"CPU", true);   // 2枚目はGPUを試さない
        Expect(batch.heavy, L"残りもCPUで処理する");
    } else if (mode == L"nas" || mode == L"nas-cpu") {
        const bool gpu = mode == L"nas";
        Batch batch;
        for (size_t c = 0; c < Cutters().size(); ++c)
            for (int i = 2; i < argc; ++i) Run(argv[i], c, batch, Format::Png, true, gpu ? L"NASのGPU" : L"NASのCPU", !gpu);
        Expect(!batch.chosen, L"PCのGPUには触らない");
    } else if (mode == L"old" || mode == L"silent") {
        Batch batch;
        int told = 0;
        batch.cutNas.switched = [&](const NasUnavailable& e) { ++told; Print(e.shown + L"このPCで透過します / " + e.detail); };
        for (int i = 0; i < 2; ++i) Run(argv[2], 1, batch, Format::Png, true, L"CPU", true);
        Expect(told == 1 && batch.cutNas.off && !batch.nas.off, L"2枚目はNASに頼まない。保存の変換は別に試す");
    } else {
        Batch batch;
        Settings s;
        s.cutout = s.cutOnNas = true;
        std::atomic<bool> cancel{false};
        std::thread stop([&] { Sleep(5000); cancel = true; });
        const ULONGLONG begin = GetTickCount64();
        bool stopped = false;
        try { Upscale({argv[2], L""}, s, cancel, batch, [](const std::wstring&) {}); }
        catch (const Cancelled&) { stopped = true; }
        stop.join();
        Expect(stopped && GetTickCount64() - begin < 13000, L"中止した");
        WIN32_FIND_DATAW d;
        HANDLE find = FindFirstFileW(L"A:\\temp\\snowshell\\*", &d);
        unsigned left = 0;
        if (find != INVALID_HANDLE_VALUE) do left += wcslen(d.cFileName) == 32; while (FindNextFileW(find, &d));
        Expect(find != INVALID_HANDLE_VALUE && !left, L"依頼のフォルダーが残らない");
    }
    printf("%d failure(s)\n", failures);
    return failures != 0;
}
