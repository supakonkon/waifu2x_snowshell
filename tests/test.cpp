// 使い方: test.exe <作業フォルダー> [項目] [制御ファイル]  （exeの隣にengines\とcpu\が必要）
// 項目を省くと、装置によらない全般の確認。装置の項目は tests/run.sh が環境を作って呼ぶ。
#include <cstdio>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "Upscale.h"
#include <avif/avif.h>
#include <webp/encode.h>
#include <webp/mux.h>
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
char At(std::wstring path, double x, double y) {
    if (path.size() > 5 && (path.substr(path.size() - 5) == L".webp" || path.substr(path.size() - 5) == L".avif")) { Normalize(path, path + L".check.png"); path += L".check.png"; }
    auto f = F(); ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> fr; ComPtr<IWICBitmapSource> c;
    if (FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))) return '?';
    d->GetFrame(0, &fr); WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, fr.Get(), &c);
    UINT w, h; c->GetSize(&w, &h); BYTE p[4]; WICRect r = {(INT)(w * x), (INT)(h * y), 1, 1}; c->CopyPixels(&r, 4, 4, p);
    if (p[3] < 40) return '-';
    const int k = (p[2] > 128) << 2 | (p[1] > 128) << 1 | (p[0] > 128);
    return "KBGcRmyW"[k];
}
std::string Corners(const std::wstring& p) { return {At(p, .2, .2), At(p, .8, .2), At(p, .2, .8), At(p, .8, .8)}; }

// 画素が完全に一致するか（透明部分の色も含む）
bool Same(std::wstring a, std::wstring b) {
    Normalize(a, a + L".a.png"); Normalize(b, b + L".b.png");
    auto f = F(); std::vector<BYTE> px[2]; int k = 0;
    for (const auto& p : {a + L".a.png", b + L".b.png"}) {
        ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> fr; ComPtr<IWICBitmapSource> c; UINT w, h;
        if (FAILED(f->CreateDecoderFromFilename(p.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d))) return false;
        d->GetFrame(0, &fr); WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, fr.Get(), &c); c->GetSize(&w, &h);
        px[k].resize((size_t)w * h * 4); c->CopyPixels(nullptr, w * 4, (UINT)px[k].size(), px[k].data()); ++k;
    }
    return !px[0].empty() && px[0] == px[1];
}

// 色の差の最大。透明度が違えば255、透明な部分の色は見ない
int Farthest(const std::wstring& a, const std::wstring& b) {
    Size m, n; const auto p = ReadPixels(a, m), q = ReadPixels(b, n);
    if (!(m == n)) return 255;
    int farthest = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i | 3] != q[i | 3]) return 255;
        if (p[i | 3]) farthest = std::max(farthest, abs(p[i] - q[i]));
    }
    return farthest;
}

// Make()と同じ4隅の、ほかのソフトが作るようなAVIF
struct AvifOptions { avifPixelFormat yuv = AVIF_PIXEL_FORMAT_YUV420; int depth = 10; avifRange range = AVIF_RANGE_LIMITED; bool alpha = false, premultiplied = false; int irot = -1, imir = -1, exif = 0, frames = 1; bool clap = false; int primaries = 1, transfer = 13; };
void MakeAvif(const std::wstring& path, UINT w, UINT h, const AvifOptions& o) {
    avifImage* image = avifImageCreate(w, h, o.depth, o.yuv);
    image->yuvRange = o.range; image->matrixCoefficients = 6; image->colorPrimaries = (avifColorPrimaries)o.primaries; image->transferCharacteristics = (avifTransferCharacteristics)o.transfer; image->alphaPremultiplied = o.premultiplied;
    std::vector<BYTE> p((size_t)w * h * 4);
    for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) {
        BYTE* q = &p[(size_t)(y * w + x) * 4]; const bool r = x >= w / 2, b = y >= h / 2;
        q[0] = r == b ? 230 : 20; q[1] = r ? 230 : 20; q[2] = b ? 230 : 20; q[3] = o.alpha && r && !b ? 0 : 255;
    }
    avifRGBImage rgb; avifRGBImageSetDefaults(&rgb, image); rgb.depth = 8; rgb.format = AVIF_RGB_FORMAT_RGBA; rgb.ignoreAlpha = !o.alpha; rgb.pixels = p.data(); rgb.rowBytes = w * 4;
    bool ok = avifImageRGBToYUV(image, &rgb) == AVIF_RESULT_OK;
    if (o.exif) { const uint8_t e[] = {'I','I',42,0,8,0,0,0,1,0,0x12,1,3,0,1,0,0,0,(uint8_t)o.exif,0,0,0,0,0,0,0}; ok = ok && avifImageSetMetadataExif(image, e, sizeof e) == AVIF_RESULT_OK; image->transformFlags = AVIF_TRANSFORM_NONE; }
    if (o.irot >= 0) image->transformFlags |= AVIF_TRANSFORM_IROT, image->irot.angle = (uint8_t)o.irot;
    if (o.imir >= 0) image->transformFlags |= AVIF_TRANSFORM_IMIR, image->imir.axis = (uint8_t)o.imir;
    if (o.clap) { image->transformFlags |= AVIF_TRANSFORM_CLAP; const avifCropRect c = {0, 0, w / 2, h / 2}; avifDiagnostics d; ok = ok && avifCleanApertureBoxFromCropRect(&image->clap, &c, w, h, &d); }
    avifEncoder* e = avifEncoderCreate(); e->speed = 9; avifRWData data = AVIF_DATA_EMPTY;
    for (int i = 0; i < o.frames; ++i) ok = ok && avifEncoderAddImage(e, image, 1, o.frames == 1 ? AVIF_ADD_IMAGE_FLAG_SINGLE : AVIF_ADD_IMAGE_FLAG_NONE) == AVIF_RESULT_OK;
    ok = ok && avifEncoderFinish(e, &data) == AVIF_RESULT_OK;
    FILE* f = _wfopen(path.c_str(), L"wb"); if (ok) fwrite(data.data, 1, data.size, f); fclose(f);
    avifRWDataFree(&data); avifEncoderDestroy(e); avifImageDestroy(image);
}

void Print(const std::wstring& s) { char b[4096]; WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, b, sizeof b, nullptr, nullptr); printf("     %s\n", b); fflush(stdout); }
bool Ends(const std::wstring& s, const std::wstring& tail) { return s.size() > tail.size() && s.substr(s.size() - tail.size()) == tail; }
bool Has(const std::wstring& s, const wchar_t* part) { return s.find(part) != std::wstring::npos; }

// 装置の切り替え。1050 Tiの名前と故障は、tests/fakegpu.cがソフトウェアVulkanに見せかけたもの。
void Devices(const std::wstring& dir, const std::wstring& what, const std::wstring& control) {
    const auto& A = Algorithms();
    const std::wstring name = L"NVIDIA GeForce GTX 1050 Ti", in = dir + L"\\in.png";
    auto set = [&](const char* text) { FILE* f = _wfopen(control.c_str(), L"wb"); fputs(text, f); fclose(f); };
    std::atomic<bool> cancel{false};
    std::wstring seen, devices;
    Batch batch;
    auto begin = [&] { batch = {}; devices.clear(); batch.device = [&](const std::wstring& d, bool warn) { devices += (warn ? L"!" : L"") + d + L"|"; }; };
    std::function<void(const std::wstring&)> step;   // 途中で故障や中止を起こす
    auto run = [&](Settings s, const std::wstring& path) {
        seen.clear();
        Result r;
        s.target = {false, 2};
        try {
            r = Upscale({path, L""}, s, cancel, batch, [&](const std::wstring& t) { if (t.find(L'%') == std::wstring::npos) seen += t + L"|"; if (step) step(t); });
            Print(L"device=" + r.device + L" note=" + r.note);
        } catch (const ImageError& e) { Print(L"error: " + e.message); }
        catch (const Cancelled&) { r.device = L"cancelled"; }
        Print(L"status " + seen);
        Print(L"shown " + devices);
        return r;
    };
    auto good = [&](const Result& r, Size size) { return !r.path.empty() && ReadSize(r.path) == size && Corners(r.path) == "RGBW"; };
    Make(in, 64, 48, false);
    const std::wstring strip = dir + L"\\alpha.png";   // どのエンジンでも横に2枚以上へ分割される、透明ありの画像
    Make(strip, 450, 100, true);   // 高さ64px以下はReal-CUGAN自体が落ちる
    begin();
    Settings s;
    if (what == L"gpu") {
        const auto gpus = ListGpus();
        for (const Gpu& g : gpus) Print(g.id + L" " + g.name + L" kind " + std::to_wstring((int)g.kind));
        Expect(gpus.size() == 2 && gpus[0].kind == GpuKind::Integrated && gpus[1].kind == GpuKind::Discrete, "integrated and discrete gpu recognised");
        for (size_t i = 0; i < A.size(); ++i) {
            begin();
            s.algorithm = i; s.noise = A[i].noises[0].level;
            const Result r = run(s, in);
            Expect(good(r, {128, 96}) && !r.cpu && r.device == name && r.note.empty() && devices == name + L"|", "auto uses the discrete gpu");
            const Result t = run(s, strip);
            Expect(!t.cpu && !t.path.empty() && ReadSize(t.path) == Size{900, 200} && Corners(t.path) == "R-BW", "tiled transparency on gpu");
        }
        const std::wstring odd = dir + L"\\odd.png";
        Make(odd, 451, 101, true);
        for (bool cpu : {false, true}) {   // 分割され、しかも奇数
            begin(); s = {}; s.algorithm = A.size() - 1; s.cpu = cpu;
            const Result r = run(s, odd);
            Expect(r.cpu == cpu && !r.path.empty() && ReadSize(r.path) == Size{902, 202} && Corners(r.path) == "R-BW", "animesharpv4: odd size, tiled, transparent");
        }
        set("swap");   // Real-CUGANだけ並びが逆
        begin(); s = {}; s.algorithm = 3;
        const Result r = run(s, in);
        Expect(good(r, {128, 96}) && r.device == name && batch.gpu.id == gpus[0].id, "the discrete gpu is found when the engine orders gpus differently");
    } else if (what == L"none") {
        const auto gpus = ListGpus();
        Expect(!PickGpu(gpus), "no usable gpu");
        for (size_t i = 0; i < A.size(); ++i) {
            begin();
            s = {}; s.algorithm = i; s.noise = A[i].noises[0].level;
            Result r = run(s, in);
            Expect(good(r, {128, 96}) && r.cpu && r.device == L"CPU" && Has(r.note, L"使えるGPUが見つかりません") && !Has(seen, L"再試行") && Has(devices, L"使えるGPUが見つかりません"), "auto starts on cpu with a reason");
            r = run(s, strip);
            Expect(r.cpu && !r.path.empty() && ReadSize(r.path) == Size{900, 200} && Corners(r.path) == "R-BW", "tiled transparency on cpu");
        }
        begin(); s = {}; s.cpu = true; s.tta = true;
        const Result r = run(s, in);
        Expect(good(r, {128, 96}) && r.note == L"CPUではTTAなし" && devices == L"CPU|", "explicit cpu, tta reported as ignored");
        begin(); s = {}; s.algorithm = 6;
        const std::wstring big = dir + L"\\big.png";
        Make(big, 1600, 1200, false);
        HANDLE t = CreateThread(nullptr, 0, [](void* c) -> DWORD { Sleep(4000); *(std::atomic<bool>*)c = true; return 0; }, &cancel, 0, nullptr);
        const ULONGLONG start = GetTickCount64();
        Expect(run(s, big).device == L"cancelled" && GetTickCount64() - start < 9000, "cancel kills a running cpu engine");
        CloseHandle(t);
    } else if (what == L"oom") {
        const std::wstring wide = dir + L"\\wide.png";
        Make(wide, 480, 360, false);
        set("maxalloc 40000000");
        Result r = run(s, wide);
        Expect(good(r, {960, 720}) && r.device == name && Has(r.note, L"縮小") && Has(seen, L"再試行"), "allocation failure shrinks tiles and stays on the gpu");
        r = run(s, wide);
        Expect(good(r, {960, 720}) && r.device == name && Has(r.note, L"縮小") && !Has(seen, L"再試行"), "next image starts with the smaller tiles");
    } else if (what == L"lost") {
        set("ok");
        Expect(run(s, in).device == name, "first image on the gpu");
        set("gone");
        Result r = run(s, in);
        Expect(good(r, {128, 96}) && r.cpu && Has(r.note, L"使えなくなり") && !Has(seen, L"再試行"), "vanished gpu switches to cpu without pointless retries");
        Expect(Has(devices, (name + L"|!GPUが使えなくなり、残りもCPUで処理（とても遅い）\n").c_str()), "device change is announced, the important part first");
        r = run(s, in);
        Expect(good(r, {128, 96}) && r.cpu && Has(r.note, L"使えなくなり") && !Has(seen, L"再試行") && !Has(seen, L"確認中"), "rest of the batch goes straight to cpu");
        begin(); set("ok");
        Expect(run(s, in).device == name, "a new batch tries the gpu again");
    } else if (what == L"broken") {   // 一覧には出るが、処理は途中で必ず失敗する
        for (size_t i : {(size_t)0, (size_t)3, (size_t)7}) {
            set("allow 2"); begin();
            s = {}; s.algorithm = i;
            Result r = run(s, in);
            Expect(good(r, {128, 96}) && r.cpu && Has(seen, L"分割128") && Has(seen, L"分割64") && Has(r.note, L"この画像だけCPU"), "device lost: smaller tiles, then cpu for this image");
            Expect(!batch.gpu.id.empty() && Has(devices, (name + L"|!GPUが一時的に使えないため、この画像だけCPUで処理（とても遅い）\n").c_str()), "one failure does not write the gpu off");
            devices.clear();
            r = run(s, in);
            Expect(good(r, {128, 96}) && r.cpu && Has(seen, L"分割64") && Has(r.note, L"使えなくなり") && batch.gpu.id.empty(), "second failure in a row writes the gpu off");
            Expect(devices.find(name + L"|!GPUが使えなくなり、残りもCPUで処理（とても遅い）\n") == 0, "gpu shown while trying, then cpu");
            set("ok");
            r = run(s, in);
            Expect(good(r, {128, 96}) && r.cpu && !Has(seen, L"再試行") && !Has(seen, L"確認中"), "no more gpu attempts in the batch");
        }
    } else if (what == L"flaky") {   // 見本まで失敗するが、次の画像では直っている
        for (int round = 0; round < 2; ++round) {   // GPUで成功すれば数え直すので、1枚おきの失敗では見限らない
            devices.clear();
            set("allow 2");
            Result r = run(s, in);
            Expect(good(r, {128, 96}) && r.cpu && Has(r.note, L"この画像だけCPU") && Has(devices, L"!GPUが一時的に使えないため、この画像だけCPUで処理（とても遅い）\n"), "sample fails too: only this image goes to cpu");
            devices.clear();
            set("ok");
            r = run(s, in);
            Expect(good(r, {128, 96}) && !r.cpu && r.device == name && r.note.empty() && devices == name + L"|" && !batch.misses, "next image is back on the gpu, and so is the display");
        }
    } else if (what == L"cancel") {   // GPUの探索が返ってこないときの中止
        ULONGLONG start = 0;
        auto later = [&] { start = GetTickCount64(); CloseHandle(CreateThread(nullptr, 0, [](void* c) -> DWORD { Sleep(3000); *(std::atomic<bool>*)c = true; return 0; }, &cancel, 0, nullptr)); };
        auto quick = [&] { const ULONGLONG t = GetTickCount64() - start; Print(std::to_wstring(t) + L" ms"); return t >= 2900 && t < 6000; };
        set("slow"); later();
        Expect(run(s, in).device == L"cancelled" && quick() && devices.empty(), "cancel while looking for gpus at the start");
        cancel = false; begin(); set("allow 2");
        step = [&](const std::wstring& t) { if (t == L"GPUを確認中") { set("slow"); later(); } };
        Expect(run(s, in).device == L"cancelled" && quick() && devices == name + L"|", "cancel while checking whether the gpu is still there");
    } else if (what == L"image") {   // この画像だけ確保が大きくて失敗し、見本や次の画像は通る
        const std::wstring large = dir + L"\\strip.png";
        Make(large, 24000, 64, false);
        set("maxalloc 17000000");
        s.algorithm = 1;
        Result r = run(s, large);
        Expect(good(r, {48000, 128}) && r.cpu && Has(r.note, L"この画像は"), "image-specific failure goes to cpu");
        Expect(!batch.gpu.id.empty() && !batch.misses && Has(devices, (name + L"|!この画像はGPUで処理できないため、CPUで処理（とても遅い）\n").c_str()), "gpu is not written off, cpu and its reason are shown");
        devices.clear();
        r = run(s, in);
        Expect(good(r, {128, 96}) && r.device == name && r.note.empty() && devices == name + L"|", "next image is back on the gpu, and so is the display");
    } else if (what == L"large") {   // 4倍のモデルで48メガピクセルを作ってから縮小する、いちばんメモリを使う経路
        const std::wstring photo = dir + L"\\large.png";
        Make(photo, 2000, 1500, false);
        s.algorithm = 7; s.cpu = true; s.target = {false, 3.5};
        Result r;
        try { r = Upscale({photo, L""}, s, cancel, batch, [](const std::wstring&) {}); } catch (const ImageError& e) { Print(e.message); }
        Expect(good(r, {7000, 5250}), "2000x1500 through a 8000x6000 intermediate");
    } else Expect(false, "unknown item");
}

// AVIFと、AVIFとWebPの小さい方
void Avif(const std::wstring& dir) {
    const std::wstring jp = dir + L"\\日本語 100% & ^テスト.v1.png", alpha = dir + L"\\alpha.png";
    Make(jp, 64, 48, false);
    Make(alpha, 64, 48, true);
    std::atomic<bool> cancel{false};
    std::wstring saved, r;
    std::function<void(const std::wstring&)> step;
    auto run = [&](const std::wstring& in, const Settings& s, const std::wstring& folder = L"") {
        Batch batch;
        try {
            const Result result = Upscale({in, folder}, s, cancel, batch, [&](const std::wstring& t) { if (step) step(t); });
            saved = result.saved;
            return result.path;
        } catch (const ImageError& e) { Print(L"error: " + (saved = e.message)); return std::wstring(L"!"); }
        catch (const Cancelled&) { return std::wstring(L"cancelled"); }
    };
    Settings s; s.target = {false, 2}; s.noise = 0;
    for (const auto& in : {jp, alpha}) {
        s.format = Format::Avif; r = run(in, s);
        Expect(Ends(r, L".avif") && saved.find(L"AVIF ") == 0 && !Has(saved, L"（"), "avif output, and says its size");
        const int farthest = Farthest(r, run(in, (s.format = Format::Png, s)));
        Print(L"farthest " + std::to_wstring(farthest));
        Expect(farthest <= 12 && HasAlpha(r) == (in == alpha), "avif output is close to png output, transparency identical");
        const auto avif = r, round = run(avif, (s.format = Format::Avif, s));
        Expect(round != L"!" && ReadSize(round) == Size{256, 192} && Corners(round) == Corners(in), "avif input to avif output");
        Size t; const auto thumb = Thumbnail(avif, 50, t);
        Expect(t == Size{50, 38} && thumb.size() == 50u * 38 * 4, "avif thumbnail");
        s.format = Format::Smaller; r = run(in, s); Print(saved);
        Expect(saved.find(Ends(r, L".avif") ? L"AVIF " : L"WebP ") == 0 && Has(saved, Ends(r, L".avif") ? L"（WebPは" : L"（AVIFは"), "smaller: extension and description agree");
        const std::wstring flat = in + L".flat.webp";
        const Saved k = SaveFinal(in, flat, {64, 48}, Format::Smaller, in); Print(k.note);
        Expect(k.format == Format::Webp && k.note.find(L"WebP ") == 0 && Has(k.note, L"（AVIFは") && Same(in, flat), "smaller: lossless webp wins on flat colours, and says so");
    }
    // ほかのソフトが作るようなAVIF
    {
        const std::wstring p = dir + L"\\made.avif";
        auto refused = [&](const wchar_t* why) { try { ReadSize(p); Thumbnail(p, 50, *std::make_unique<Size>()); } catch (const ImageError& e) { Print(e.message); return Has(e.message, why); } return false; };
        for (avifPixelFormat yuv : {AVIF_PIXEL_FORMAT_YUV420, AVIF_PIXEL_FORMAT_YUV422, AVIF_PIXEL_FORMAT_YUV444}) for (int depth : {8, 10, 12}) for (avifRange range : {AVIF_RANGE_LIMITED, AVIF_RANGE_FULL}) for (int a : {0, 1, 2}) {
            AvifOptions o; o.yuv = yuv; o.depth = depth; o.range = range; o.alpha = a; o.premultiplied = a == 2;
            MakeAvif(p, 65, 49, o);
            if (!(ReadSize(p) == Size{65, 49}) || HasAlpha(p) != (a > 0) || Corners(p) != (a ? "R-BW" : "RGBW")) { printf("     yuv %d depth %d range %d alpha %d\n", yuv, depth, range, a); ++failures; }
        }
        Expect(!failures, "avif subsampling, depth, range and alpha");
        AvifOptions o; o.yuv = AVIF_PIXEL_FORMAT_YUV400; MakeAvif(p, 64, 48, o);
        const std::string gray = Corners(p); Print(std::wstring(gray.begin(), gray.end()));
        Expect(gray == "KWKW", "monochrome avif");
        const char* turned[4][3] = {{"RGBW", "BWRG", "GRWB"}, {"GWRB", "RBGW", "WGBR"}, {"WBGR", "GRWB", "BWRG"}, {"BRWG", "WGBR", "RBGW"}};   // [左回りの角度][反転なし、上下、左右]
        for (int angle = 0; angle < 4; ++angle) for (int mirror = -1; mirror < 2; ++mirror) {
            o = {}; o.irot = angle; o.imir = mirror; o.exif = 6;   // EXIFの向きは見ない
            MakeAvif(p, 64, 48, o);
            Expect(Corners(p) == turned[angle][mirror + 1] && ReadSize(p).w == (angle % 2 ? 48u : 64u), "avif rotation and mirror, exif orientation ignored");
        }
        o = {}; o.clap = true; o.irot = 1; MakeAvif(p, 64, 48, o);
        Expect(ReadSize(p) == Size{24, 32} && Corners(p) == "RRRR", "avif clean aperture, then rotation");
        o = {}; o.primaries = 12; MakeAvif(p, 64, 48, o);
        SaveFinal(p, p + L".webp", {64, 48}, Format::Webp, p);
        FILE* f = _wfopen((p + L".webp").c_str(), L"rb"); std::string d(200000, 0); d.resize(fread(&d[0], 1, d.size(), f)); fclose(f);
        Expect(d.find("ICCP") != std::string::npos && d.find("mntrRGB XYZ ") != std::string::npos, "display p3 without icc gets a profile");
        for (int transfer : {13, 8}) {   // XYZ（10番）は原色のyが0
            o = {}; o.primaries = 10; o.transfer = transfer; MakeAvif(p, 64, 48, o);
            SaveFinal(p, p + L".webp", {64, 48}, Format::Webp, p);
            f = _wfopen((p + L".webp").c_str(), L"rb"); d.assign(200000, 0); d.resize(fread(&d[0], 1, d.size(), f)); fclose(f);
            Expect(d.find("WEBP") == 8 && d.find("ICCP") == std::string::npos && Corners(p + L".webp") == "RGBW", "xyz primaries give no broken profile");
        }
        o = {}; o.transfer = 16; MakeAvif(p, 64, 48, o); Expect(refused(L"HDR"), "pq avif refused");
        o = {}; o.transfer = 18; MakeAvif(p, 64, 48, o); Expect(refused(L"HDR"), "hlg avif refused");
        o = {}; o.frames = 3; MakeAvif(p, 64, 48, o); Expect(refused(L"アニメーション"), "animated avif refused");
        MakeAvif(p, 64, 48, {});
        f = _wfopen(p.c_str(), L"rb+"); fseek(f, 0, SEEK_END); const long length = ftell(f); _chsize(_fileno(f), length - 40); fclose(f);
        Expect(refused(L"AVIFを読めません"), "truncated avif refused");
    }
    {
        const std::wstring noisy = dir + L"\\noisy.png", wide = dir + L"\\wide.png", out = dir + L"\\saved.tmp";
        std::vector<BYTE> px(2400 * 1800 * 4, 255);
        unsigned n = 1;
        for (size_t i = 0; i < px.size(); ++i) if (i % 4 != 3) n = n * 1103515245 + 12345, px[i] = (BYTE)(100 + (n >> 16) % 24);
        WritePixels(noisy, {2400, 1800}, px, false);
        Saved k = SaveFinal(noisy, out, {2400, 1800}, Format::Smaller, noisy); Print(k.note);
        Expect(k.format == Format::Avif && k.note.find(L"AVIF ") == 0 && Has(k.note, L"（WebPは"), "smaller: avif wins on noise, and says so");
        Make(wide, 16384, 64, false);
        k = SaveFinal(wide, out, {16384, 64}, Format::Smaller, wide); Print(k.note);
        Expect(k.format == Format::Avif && Has(k.note, L"WebPは作れません：1辺16383pxまで"), "smaller: keeps the avif when webp is impossible");
        DeleteFileW(out.c_str());
        for (Format f : {Format::Avif, Format::Webp, Format::Smaller}) {
            std::atomic<bool> stop{false};
            HANDLE t = CreateThread(nullptr, 0, [](void* c) -> DWORD { Sleep(700); *(std::atomic<bool>*)c = true; return 0; }, &stop, 0, nullptr);
            const ULONGLONG start = GetTickCount64();
            SaveFinal(noisy, out, {2400, 1800}, f, noisy, &stop);
            Print(std::to_wstring(GetTickCount64() - start) + L" ms");
            Expect(stop && !Exists(out) && GetTickCount64() - start < 2500, "cancel while encoding returns early and writes nothing");
            WaitForSingleObject(t, INFINITE); CloseHandle(t);
        }
        SaveFinal(jp, out, {64, 48}, Format::Avif, jp);   // 捨てたエンコードが残っていても、次は順番を待って終わる
        Expect(Exists(out), "next avif works after a discarded one");
        DeleteFileW(out.c_str());
        step = [&](const std::wstring& t) { if (t == L"保存中") CloseHandle(CreateThread(nullptr, 0, [](void* c) -> DWORD { Sleep(150); *(std::atomic<bool>*)c = true; return 0; }, &cancel, 0, nullptr)); };
        s = {}; s.noise = 0; s.format = Format::Smaller; s.target = {false, 1};
        CreateDirectoryW((dir + L"\\stopped").c_str(), nullptr);
        const std::wstring small = dir + L"\\stopped\\small.png";
        WritePixels(small, {900, 700}, std::vector<BYTE>(px.begin(), px.begin() + 900 * 700 * 4), false);
        Expect(run(small, s, dir + L"\\stopped") == L"cancelled", "cancel while saving");
        step = nullptr; cancel = false;
        Expect(RemoveDirectoryW((dir + L"\\stopped_upscaled").c_str()), "cancelled save leaves nothing behind");
        s.target = {false, 2.01};
        Expect(run(wide, s) == L"!" && Has(saved, L"AVIFは1辺32768px"), "avif size limit reported before work");
    }
}

// 保存先。A:\は、tests/run.shがdir\aに割り当てる。wantedは割り当ててあるか。
void Place(const std::wstring& dir, bool wanted) {
    const std::wstring a = dir + L"\\a", one = dir + L"\\one", two = dir + L"\\two", set = dir + L"\\写真 1";
    if (Exists(L"A:\\") != wanted) { Expect(false, "A: is not as tests/run.sh sets it up"); return; }
    for (const auto& f : {one, two, set, set + L"\\中", set + L"\\中\\奥"}) CreateDirectoryW(f.c_str(), nullptr);
    for (const auto& f : {one + L"\\絵.png", two + L"\\絵.png", set + L"\\上.png", set + L"\\中\\奥\\下.png"}) Make(f, 64, 48, false);
    std::atomic<bool> cancel{false};
    std::wstring error;
    auto writable = [&] { try { CheckWritable(L"A:"); return true; } catch (const ImageError& e) { Print(error = e.message); return false; } };
    auto run = [&](const Job& job, const wchar_t* place) {
        Settings s; s.place = place; s.algorithm = 7;
        Batch batch;
        try { const std::wstring p = Upscale(job, s, cancel, batch, [](const std::wstring&) {}).path; Print(p.find(dir) ? p : L"..." + p.substr(dir.size())); return ReadSize(p) == Size{128, 96} && Corners(p) == "RGBW" ? p : L"broken"; }
        catch (const ImageError& e) { Print(e.message); return std::wstring(L"!"); }
    };
    const Job single{one + L"\\絵.png", L""}, other{two + L"\\絵.png", L""}, top{set + L"\\上.png", set}, deep{set + L"\\中\\奥\\下.png", set};
    const std::wstring tail = L"_esrgan-fast_x2";
    if (!wanted) {
        Expect(!writable() && Has(error, L"A:\\ に書き込めません"), "no A: drive is noticed before the work starts");
        Expect(run(single, L"A:") == L"!", "no A: drive: reported, not saved elsewhere");
        return;
    }
    Expect(writable(), "A: is writable");
    { WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW(L"A:\\~snowshell*", &d); Expect(h == INVALID_HANDLE_VALUE, "the check leaves nothing on A:"); if (h != INVALID_HANDLE_VALUE) FindClose(h); }
    Expect(run(single, L"") == one + L"\\絵" + tail + L".png", "single image, next to the original");
    Expect(run(top, L"") == set + L"_upscaled\\上" + tail + L".png" && run(deep, L"") == set + L"_upscaled\\中\\奥\\下" + tail + L".png", "folder, next to the original folder");
    // 同じJobのまま保存先だけを変える
    Expect(run(single, L"A:") == L"A:\\絵" + tail + L".png" && Exists(a + L"\\絵" + tail + L".png"), "single image to the root of A:");
    Expect(run(top, L"A:") == L"A:\\写真 1_upscaled\\上" + tail + L".png" && run(deep, L"A:") == L"A:\\写真 1_upscaled\\中\\奥\\下" + tail + L".png" && Exists(a + L"\\写真 1_upscaled\\中\\奥\\下" + tail + L".png"), "folder to A:, structure kept");
    Expect(run(other, L"A:") == L"A:\\絵" + tail + L"_1.png" && Exists(L"A:\\絵" + tail + L".png"), "same name from another folder: both kept on A:");
    Make(L"A:\\直下.png", 64, 48, false);
    Expect(run({L"A:\\直下.png", L""}, L"") == L"A:\\直下" + tail + L".png", "image in the root of a drive, saved next to it");
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring dir = argv[1];
    if (argc > 2) {
        if (std::wstring(argv[2]) == L"avif") Avif(dir);
        else if (std::wstring(argv[2]) == L"place" || std::wstring(argv[2]) == L"noplace") Place(dir, argv[2][0] == L'p');
        else Devices(dir, argv[2], argc > 3 ? argv[3] : L"");
        printf("%d failure(s)\n", failures);
        return failures != 0;
    }
    const auto& A = Algorithms();

    for (const auto& a : A) for (const auto& n : a.noises) for (double f : {1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 8.0, 16.0}) {
        const Size in{101, 67}, out = TargetSize(in, {false, f});
        double total = 1;
        bool available = true;
        for (const Pass& p : PlanPasses(a, n.level, in, out)) {
            total *= p.scale;
            const std::wstring e = EnginePath(a, false);
            std::wstring m = e.substr(0, e.find_last_of(L'\\') + 1) + a.model + L"\\";
            if (std::wstring(a.engine) == L"waifu2x") m += (p.noise < 0 ? L"" : L"noise" + std::to_wstring(p.noise) + L"_") + std::wstring(p.scale == 1 ? L"model" : L"scale2.0x_model");
            else if (a.esrgan()) { m = e.substr(0, e.find_last_of(L'\\') + 1) + L"models\\" + a.model; if (std::wstring(a.model) == L"realesr-animevideov3") m += L"-x" + std::to_wstring(p.scale); available = available && (m.find(L"x4plus") == std::wstring::npos || p.scale == 4); }
            else m += L"up" + std::to_wstring(p.scale) + L"x-" + (p.noise < 0 ? L"conservative" : p.noise == 0 ? L"no-denoise" : L"denoise" + std::to_wstring(p.noise) + L"x");
            available = available && Exists(m + L".bin") && Exists(m + L".param");
        }
        if (total < f - 1e-9 || !available) { printf("%ls noise %d x%g total %g model %d\n", a.tag, n.level, f, total, available); ++failures; }
    }
    Expect(!failures, "all algorithm/noise/scale plans reach target with an existing model");
    Expect(TargetSize({1000, 333}, {true, 3840}) == Size{3840, 1279}, "long edge landscape");
    Expect(TargetSize({333, 1000}, {true, 3840}) == Size{1279, 3840}, "long edge portrait");
    Expect(TargetSize({1000, 333}, {ByShortEdge, 2160}) == Size{6486, 2160}, "short edge landscape");
    Expect(TargetSize({333, 1000}, {ByShortEdge, 2160}) == Size{2160, 6486}, "short edge portrait");
    Expect(TargetSize({700, 700}, {ByShortEdge, 1080}) == Size{1080, 1080}, "short edge square");
    Expect(TargetSize({100000, 1}, {ByShortEdge, 65535}) == Size{4294967295u, 65535} && TargetSize({1, 100000}, {ByShortEdge, 65535}) == Size{65535, 4294967295u}, "size beyond 32 bits stops at the limit");
    Expect(ByScale == 0 && ByLongEdge == 1 && ByShortEdge == 2 && ByMegapixel == 3, "numbers in the settings file unchanged");
    Expect(TargetSize({1000, 1500}, {ByMegapixel, 8}) == Size{2365, 3547}, "megapixels portrait, the example in the issue");
    Expect(TargetSize({1500, 1000}, {ByMegapixel, 8}) == Size{3547, 2365}, "megapixels landscape");
    Expect(TargetSize({700, 700}, {ByMegapixel, 1}) == Size{1024, 1024} && TargetSize({1024, 1024}, {ByMegapixel, 1}) == Size{1024, 1024} && TargetSize({100000, 100000}, {ByMegapixel, 256}) == Size{16384, 16384}, "one megapixel is 1024x1024; no 32-bit overflow");
    bool close = true;
    for (Size in : {Size{1000, 1500}, Size{1920, 1080}, Size{333, 1000}, Size{64, 48}, Size{4000, 101}, Size{777, 778}}) for (double mp : {0.1, 0.5, 1.0, 2.5, 8.0, 32.0, 256.0}) {
        const Size out = TargetSize(in, {ByMegapixel, mp});
        const double pixels = mp * 1048576, f = std::sqrt(pixels / ((double)in.w * in.h));
        // 各辺のずれは丸めの0.5pxまで。総画素数のずれも、その分だけ
        close = close && std::abs(out.w - in.w * f) <= 0.5 && std::abs(out.h - in.h * f) <= 0.5 && std::abs((double)out.w * out.h - pixels) <= 0.5 * (out.w + out.h) + 1;
    }
    Expect(close, "megapixels: aspect ratio kept and pixel count met, within rounding of each edge");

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
    std::wstring seen, error;
    Batch batch;
    auto run = [&](const std::wstring& in, Settings s, const std::wstring& folder = L"") {
        batch = {};
        try { return Upscale({in, folder}, s, cancel, batch, [&](const std::wstring& t) { seen += t + L"|"; }).path; }
        catch (const ImageError& e) { error = e.message; printf("     error: "); for (wchar_t c : e.message) c < 128 ? printf("%c", (char)c) : printf("\\u%04x", c); puts(""); return std::wstring(L"!"); }
        catch (const Cancelled&) { return std::wstring(L"cancelled"); }
    };
    for (UINT w : {100000, 65538}) {   // 65538は、32bitで折り返すと65534になり、元より小さく見える
        const std::wstring thin = dir + L"\\thin.png";
        Make(thin, w, 1, false);
        Settings s; s.target = {ByShortEdge, 65535};
        Expect(run(thin, s) == L"!" && Has(error, L"出力が大きすぎます"), "output beyond 32 bits refused as too large");
    }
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
    Expect(Ends(r, L"_waifu2x_150px.png"), "long edge name unchanged");
    s.target = {ByShortEdge, 150};
    r = run(jp, s);
    Expect(r != L"!" && ReadSize(r) == Size{200, 150} && Corners(r) == "RGBW" && Ends(r, L"_waifu2x_short150px.png"), "waifu2x short edge via 2 passes and downscale, told apart by name");
    s.target = {ByMegapixel, 0.1};
    r = run(jp, s);
    Expect(r != L"!" && ReadSize(r) == Size{374, 280} && ReadSize(r) == TargetSize({64, 48}, s.target) && Corners(r) == "RGBW" && Ends(r, L"_waifu2x_0.1mp.png"), "waifu2x megapixels: planned size and name");
    s.algorithm = 3; s.noise = 2; s.target = {false, 3}; seen.clear();
    const std::wstring set = dir + L"\\set 100%";
    for (const wchar_t* sub : {L"", L"\\深い", L"\\深い\\階層"}) CreateDirectoryW((set + sub).c_str(), nullptr);
    Make(set + L"\\深い\\階層\\絵.png", 64, 48, false);
    r = run(set + L"\\深い\\階層\\絵.png", s, set);
    Expect(r == set + L"_upscaled\\深い\\階層\\絵_cugan_x3.png" && ReadSize(r) == Size{192, 144} && seen.find(L"2/2") != std::wstring::npos, "cugan noise 2 x3 via 2 passes, nested output");
    s = {}; s.noise = 1; s.target = {false, 1};
    r = run(jp, s);
    Expect(r != L"!" && ReadSize(r) == Size{64, 48}, "denoise only x1");
    s.target = {false, 1.5}; s.format = Format::Jpeg;
    r = run(jp, s);
    Expect(r.size() > 4 && r.substr(r.size() - 4) == L".jpg" && ReadSize(r) == Size{96, 72}, "jpeg x1.5");
    const std::wstring alpha = dir + L"\\alpha.png";
    Make(alpha, 64, 48, true);
    r = run(alpha, s);
    Expect(r.size() > 4 && r.substr(r.size() - 4) == L".png" && Corners(r) == "R-BW", "alpha kept; jpeg falls back to png");
    s.format = Format::Webp; s.target = {false, 2};
    for (const auto& in : {jp, alpha}) {
        s.format = Format::Png; const auto png = run(in, s);
        s.format = Format::Webp; const auto webp = run(in, s);
        Expect(webp.size() > 5 && webp.substr(webp.size() - 5) == L".webp" && Same(png, webp), "webp output is pixel-identical to png output");
        const auto round = run(webp, s);
        Expect(round != L"!" && ReadSize(round) == Size{256, 192} && Corners(round) == Corners(in), "webp input to webp output");
        Size t; const auto thumb = Thumbnail(webp, 50, t);
        Expect(t == Size{50, 38} && thumb.size() == 50u * 38 * 4, "webp thumbnail");
    }
    // 可逆と、ICC・EXIF付きの読み書き
    {
        const std::wstring lossless = dir + L"\\icc.webp";
        const std::string icc = "fake profile bytes 123";
        std::vector<BYTE> px(40 * 30 * 4);
        for (size_t i = 0; i < px.size(); ++i) px[i] = (BYTE)(i * 7919 >> 3);
        uint8_t* encoded = nullptr; const size_t n = WebPEncodeLosslessBGRA(px.data(), 40, 30, 160, &encoded);
        WebPData raw = {encoded, n}, whole = {}, i = {(const uint8_t*)icc.data(), icc.size()};
        const uint8_t exif[] = {'I','I',42,0,8,0,0,0,1,0,0x12,1,3,0,1,0,0,0,6,0,0,0,0,0,0,0};
        WebPData x = {exif, sizeof exif};
        WebPMux* mux = WebPMuxCreate(&raw, 1); WebPMuxSetChunk(mux, "ICCP", &i, 1); WebPMuxSetChunk(mux, "EXIF", &x, 1); WebPMuxAssemble(mux, &whole);
        FILE* f = _wfopen(lossless.c_str(), L"wb"); fwrite(whole.bytes, 1, whole.size, f); fclose(f);
        Expect(ReadSize(lossless) == Size{30, 40}, "webp exif orientation");
        const std::wstring copy = dir + L"\\copy.webp", upright = dir + L"\\upright.png";
        Normalize(lossless, upright);
        SaveFinal(upright, copy, {30, 40}, Format::Webp, lossless);
        Expect(Same(upright, copy), "noisy transparent webp is lossless including hidden colours");
        FILE* g = _wfopen(copy.c_str(), L"rb"); std::string d(200000, 0); d.resize(fread(&d[0], 1, d.size(), g)); fclose(g);
        Expect(d.find(icc) != std::string::npos, "icc carried from webp to webp");
    }
    s = {}; s.algorithm = 7; s.target = {false, 2};
    r = run(alpha, s);
    Expect(r != L"!" && ReadSize(r) == Size{128, 96} && Corners(r) == "R-BW", "esrgan x2 with transparency");
    s = {}; s.format = Format::Webp; s.target = {true, 16384};
    Expect(run(jp, s) == L"!", "webp size limit reported before work");
    const auto gpus = ListGpus();
    for (const Gpu& g : gpus) printf("     gpu %ls: %ls\n", g.id.c_str(), g.name.c_str());
    s = {}; s.noise = 0; s.target = {false, 2};
    Expect(!gpus.empty(), "gpu listed");
    s.cpu = true;
    for (size_t i = 0; i < A.size(); ++i) {
        s.algorithm = i; s.noise = A[i].noises.back().level;
        r = run(jp, s);
        Expect(r != L"!" && ReadSize(r) == Size{128, 96} && Corners(r) == "RGBW", "every algorithm on cpu");
        s.algorithm = i; r = run(alpha, s);
        Expect(r != L"!" && ReadSize(r) == Size{128, 96} && Corners(r) == "R-BW", "every algorithm on cpu with transparency");
    }
    s.algorithm = 3; s.noise = 0; s.tta = true; Expect(run(jp, s) != L"!", "cugan on cpu, tta ignored");
    s = {};
    s.format = Format::Png; s.target = {true, 32};
    Expect(run(jp, s) == L"!", "refuses to shrink");
    s.target = {ByShortEdge, 47};
    Expect(run(jp, s) == L"!", "refuses to shrink by short edge");
    const std::wstring over = dir + L"\\over.png";
    Make(over, 400, 300, false);   // 0.1MPは104858画素で、元は120000画素
    s.target = {ByMegapixel, 0.1};
    Expect(run(over, s) == L"!" && Has(error, L"元画像が指定サイズより大きい"), "refuses to shrink by megapixels");
    s.target = {ByShortEdge, 65535};
    Expect(run(jp, s) == L"!", "short edge too large reported before work");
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
