// 使い方: test.exe <作業フォルダー>  （exeの隣にengines\が必要。GPUがなければCPUで動く）
#include <cstdio>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "Upscale.h"
using Microsoft::WRL::ComPtr;

int failures = 0;
void Expect(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); fflush(stdout); failures += !ok; }
bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

ComPtr<IWICImagingFactory> F() { ComPtr<IWICImagingFactory> f; CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)); return f; }

// 4隅を色分けした画像。orientationを付けるとEXIF入りJPEGになる。
void Make(const std::wstring& path, UINT w, UINT h, bool alpha, int orientation = 0, bool black = false) {
    auto f = F();
    std::vector<BYTE> p((size_t)w * h * 4);
    for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) {
        BYTE* q = &p[(size_t)(y * w + x) * 4];
        const bool r = x >= w / 2, b = y >= h / 2;
        q[2] = black ? 0 : !r && !b ? 230 : r && b ? 230 : 20;  // 左上=赤 右上=緑 左下=青 右下=白
        q[1] = black ? 0 : r ? 230 : 20;
        q[0] = black ? 0 : b ? 230 : 20;
        q[3] = alpha && r && !b ? 0 : 255;
    }
    ComPtr<IWICBitmap> bitmap; ComPtr<IWICStream> s; ComPtr<IWICBitmapEncoder> e; ComPtr<IWICBitmapFrameEncode> fr;
    f->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGRA, w * 4, (UINT)p.size(), p.data(), &bitmap);
    f->CreateStream(&s); s->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    f->CreateEncoder(orientation ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &e);
    e->Initialize(s.Get(), WICBitmapEncoderNoCache); e->CreateNewFrame(&fr, nullptr); fr->Initialize(nullptr); fr->SetSize(w, h);
    WICPixelFormatGUID g = alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    fr->SetPixelFormat(&g);
    ComPtr<IWICBitmapSource> c; WICConvertBitmapSource(g, bitmap.Get(), &c);
    fr->WriteSource(c.Get(), nullptr); fr->Commit(); e->Commit(); e.Reset(); fr.Reset(); s.Reset();
    if (orientation) {   // SOI直後にAPP1を差し込む
        FILE* in = _wfopen(path.c_str(), L"rb"); std::string d; char b[4096]; size_t n;
        while ((n = fread(b, 1, sizeof b, in)) > 0) d.append(b, n);
        fclose(in);
        const unsigned char app1[] = {0xff,0xe1,0,34,'E','x','i','f',0,0,'M','M',0,42,0,0,0,8,0,1,1,0x12,0,3,0,0,0,1,0,(unsigned char)orientation,0,0,0,0,0,0};
        d.insert(2, (const char*)app1, sizeof app1);
        FILE* out = _wfopen(path.c_str(), L"wb"); fwrite(d.data(), 1, d.size(), out); fclose(out);
    }
}
// 相対位置の画素を R/G/B/W/K/透明(-) の1文字で返す
char At(const std::wstring& path, double x, double y) {
    auto f = F(); ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> fr; ComPtr<IWICBitmapSource> c;
    if (FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))) return '?';
    d->GetFrame(0, &fr); WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, fr.Get(), &c);
    UINT w, h; c->GetSize(&w, &h); BYTE p[4]; WICRect r = {(INT)(w * x), (INT)(h * y), 1, 1}; c->CopyPixels(&r, 4, 4, p);
    if (p[3] < 40) return '-';
    const int k = (p[2] > 128) << 2 | (p[1] > 128) << 1 | (p[0] > 128);
    return "KBGcRmyW"[k];
}
std::string Corners(const std::wstring& p) { return {At(p, .2, .2), At(p, .8, .2), At(p, .2, .8), At(p, .8, .8)}; }

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring dir = argv[1];
    const auto& A = Algorithms();

    for (const auto& a : A) for (const auto& n : a.noises) for (double f : {1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 8.0, 16.0}) {
        const Size in{101, 67}, out = TargetSize(in, {false, f});
        double total = 1;
        bool available = true;
        for (const Pass& p : PlanPasses(a, n.level, in, out)) {
            total *= p.scale;
            const std::wstring e = EnginePath(a);
            std::wstring m = e.substr(0, e.find_last_of(L'\\') + 1) + a.model + L"\\";
            if (std::wstring(a.engine) == L"waifu2x") m += (p.noise < 0 ? L"" : L"noise" + std::to_wstring(p.noise) + L"_") + std::wstring(p.scale == 1 ? L"model" : L"scale2.0x_model");
            else m += L"up" + std::to_wstring(p.scale) + L"x-" + (p.noise < 0 ? L"conservative" : p.noise == 0 ? L"no-denoise" : L"denoise" + std::to_wstring(p.noise) + L"x");
            available = available && Exists(m + L".bin") && Exists(m + L".param");
        }
        if (total < f - 1e-9 || !available) { printf("%ls noise %d x%g total %g model %d\n", a.tag, n.level, f, total, available); ++failures; }
    }
    Expect(!failures, "all algorithm/noise/scale plans reach target with an existing model");
    Expect(TargetSize({1000, 333}, {true, 3840}) == Size{3840, 1279}, "long edge landscape");
    Expect(TargetSize({333, 1000}, {true, 3840}) == Size{1279, 3840}, "long edge portrait");

    const char* expect[] = {"", "RGBW", "GRWB", "WBGR", "BWRG", "RBGW", "BRWG", "WGBR", "GWRB"};
    for (int o = 1; o <= 8; ++o) {
        const std::wstring p = dir + L"\\exif" + std::to_wstring(o) + L".jpg", q = p + L".png";
        Make(p, 64, 48, false, o);
        Normalize(p, q);
        const std::string got = Corners(q);
        printf("     orientation %d: %s\n", o, got.c_str());
        Expect(got == expect[o] && ReadSize(q) == ReadSize(p) && ReadSize(p).w == (o >= 5 ? 48u : 64u), "exif orientation");
    }

    std::atomic<bool> cancel{false};
    std::wstring seen;
    auto run = [&](const std::wstring& in, Settings s, const std::wstring& folder = L"") {
        try { return Upscale({in, folder}, s, cancel, [&](const std::wstring& t) { seen += t + L"|"; }); }
        catch (const ImageError& e) { printf("     error: "); for (wchar_t c : e.message) c < 128 ? printf("%c", (char)c) : printf("\\u%04x", c); puts(""); return std::wstring(L"!"); }
        catch (const Cancelled&) { return std::wstring(L"cancelled"); }
    };
    const std::wstring jp = dir + L"\\日本語 100% & ^テスト.v1.png";
    Make(jp, 64, 48, false);
    for (size_t i = 0; i < A.size(); ++i) {
        Settings s; s.algorithm = i; s.noise = A[i].noises.back().level; s.target = {false, 2};
        const auto r = run(jp, s);
        printf("     algorithm %d\n", (int)i);
        Expect(r != L"!" && ReadSize(r) == Size{128, 96} && Corners(r) == "RGBW", "real engine x2");
    }
    Settings s; s.target = {false, 2}; s.noise = 0;
    const auto again = run(jp, s), third = run(jp, s);
    Expect(again != third && Exists(again) && Exists(third) && third.find(L"_x2_") != std::wstring::npos, "never overwrites");
    s.target = {true, 150};
    auto r = run(jp, s);
    Expect(r != L"!" && ReadSize(r) == Size{150, 113} && Corners(r) == "RGBW", "waifu2x long edge via 2 passes and downscale");
    s.algorithm = 3; s.noise = 2; s.target = {false, 3}; seen.clear();
    r = run(jp, s, dir + L"\\out\\深い\\階層");
    Expect(r != L"!" && ReadSize(r) == Size{192, 144} && seen.find(L"2/2") != std::wstring::npos, "cugan noise 2 x3 via 2 passes, nested output");
    s = {}; s.noise = 1; s.target = {false, 1};
    r = run(jp, s);
    Expect(r != L"!" && ReadSize(r) == Size{64, 48}, "denoise only x1");
    s.target = {false, 1.5}; s.jpeg = true;
    r = run(jp, s);
    Expect(r.size() > 4 && r.substr(r.size() - 4) == L".jpg" && ReadSize(r) == Size{96, 72}, "jpeg x1.5");
    const std::wstring alpha = dir + L"\\alpha.png";
    Make(alpha, 64, 48, true);
    r = run(alpha, s);
    Expect(r.size() > 4 && r.substr(r.size() - 4) == L".png" && Corners(r) == "R-BW", "alpha kept; jpeg falls back to png");
    s.jpeg = false; s.target = {true, 32};
    Expect(run(jp, s) == L"!", "refuses to shrink");
    s.target = {false, 2};
    const std::wstring black = dir + L"\\black.png";
    Make(black, 64, 48, false, 0, true);
    Expect(run(black, s) != L"!", "genuinely black input accepted");
    FILE* f = _wfopen((dir + L"\\broken.png").c_str(), L"wb"); fputs("not an image", f); fclose(f);
    Expect(run(dir + L"\\broken.png", s) == L"!", "broken input reported");
    cancel = true;
    Expect(run(jp, s) == L"cancelled", "cancel before engine");
    cancel = false;
    const std::wstring big = dir + L"\\big.png";
    Make(big, 1600, 1200, false);
    s.tta = true;
    HANDLE t = CreateThread(nullptr, 0, [](void* c) -> DWORD { Sleep(4000); *(std::atomic<bool>*)c = true; return 0; }, &cancel, 0, nullptr);
    const ULONGLONG start = GetTickCount64();
    Expect(run(big, s) == L"cancelled" && GetTickCount64() - start < 9000, "cancel kills running engine");
    CloseHandle(t);
    for (const wchar_t* pattern : {L"\\~snowshell*", L"\\big_*"}) {
        WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW((dir + pattern).c_str(), &d);
        Expect(h == INVALID_HANDLE_VALUE, "no leftovers in output folder");
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }
    printf("%d failure(s)\n", failures);
    return failures != 0;
}
