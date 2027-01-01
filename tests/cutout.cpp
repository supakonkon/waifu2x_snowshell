// 透過の処理テスト。使い方： cutout-test.exe <pc|nas|nas-cpu|old|silent|cancel> 画像... （engines入りの実行フォルダーに置く）
// pc: 全モデルをこのPCのCPUで通し、GPUが使えないときの切り替えも見る。
// ほかは A:\ を見るワーカーが要る。nas: 1.12、nas-cpu: 1.12を環境変数 CUTOUT_GPU=0 で、old: 1.11、silent: なし、cancel: 1.12。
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
        size_t clear = 0, solid = 0;
        for (size_t i = 3; i < p.size(); i += 4) clear += p[i] < 10, solid += p[i] > 245;
        const size_t least = p.size() / 4 / 50;
        Expect(size == ReadSize(path) && HasAlpha(r.path) && clear > least && solid > least && r.device == device && noted == !r.note.empty(),
            r.path + L" " + std::to_wstring((GetTickCount64() - begin) / 1000) + L"秒 透明" + std::to_wstring(clear * 400 / p.size()) + L"% " + r.saved + L" 装置=" + r.device + L" " + r.note);
    } catch (const ImageError& e) { Expect(false, e.message); }
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    const std::wstring mode = argv[1];
    if (mode == L"pc") {
        for (size_t c = 0; c < Cutters().size(); ++c)
            for (int i = 2; i < argc; ++i) { Batch batch; Run(argv[i], c, batch, i == 2 ? Format::Webp : Format::Png, false, L"CPU", true); }
        for (size_t c : {2, 4}) {   // GGUFとONNXで1つずつ。2枚目はGPUを試さずにCPUで処理する
            Batch batch;
            batch.chosen = true;
            batch.gpu = {L"0", L"存在しないGPU", GpuKind::Discrete};
            for (int i = 0; i < 2; ++i) Run(argv[2], c, batch, Format::Jpeg, false, L"CPU", true);
            Expect(batch.heavy, L"残りもCPUで処理する");
        }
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
        for (int i = 0; i < 2; ++i) Run(argv[2], 2, batch, Format::Png, true, L"CPU", true);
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
        if (find != INVALID_HANDLE_VALUE) do left += d.cFileName[0] != L'.'; while (FindNextFileW(find, &d));
        Expect(find != INVALID_HANDLE_VALUE && !left, L"依頼のフォルダーが残らない");
    }
    printf("%d failure(s)\n", failures);
    return failures != 0;
}
