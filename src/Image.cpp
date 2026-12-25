#include "Image.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>
#include <avif/avif.h>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

// Windows 10以降の縮小向け補間。mingwのヘッダーに名前がない。
const auto HighQualityCubic = (WICBitmapInterpolationMode)4;

namespace {
void Check(HRESULT hr, const wchar_t* what) {
    if (FAILED(hr)) throw ImageError{std::wstring(what) + L"：" + WindowsError((DWORD)hr)};
}

ComPtr<IWICImagingFactory> Factory() {
    ComPtr<IWICImagingFactory> f;
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)), L"画像機能を開始できません");
    return f;
}

ComPtr<IWICBitmapFrameDecode> Open(IWICImagingFactory* f, const std::wstring& path) {
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    Check(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder), L"画像を読めません");
    Check(decoder->GetFrame(0, &frame), L"画像を読めません");
    return frame;
}

int Orientation(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader))) return 1;
    for (const wchar_t* query : {L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}"}) {
        PROPVARIANT v;
        PropVariantInit(&v);
        const bool ok = SUCCEEDED(reader->GetMetadataByName(query, &v)) && v.vt == VT_UI2;
        const int value = ok ? v.uiVal : 0;
        PropVariantClear(&v);
        if (value >= 1 && value <= 8) return value;
    }
    return 1;
}

bool Transparent(IWICImagingFactory* f, IWICBitmapSource* source) {
    WICPixelFormatGUID format;
    Check(source->GetPixelFormat(&format), L"画像形式を判定できません");
    if (IsEqualGUID(format, GUID_WICPixelFormat1bppIndexed) || IsEqualGUID(format, GUID_WICPixelFormat2bppIndexed) ||
        IsEqualGUID(format, GUID_WICPixelFormat4bppIndexed) || IsEqualGUID(format, GUID_WICPixelFormat8bppIndexed)) {
        ComPtr<IWICPalette> palette;
        BOOL alpha = FALSE;
        return SUCCEEDED(f->CreatePalette(&palette)) && SUCCEEDED(source->CopyPalette(palette.Get())) &&
            SUCCEEDED(palette->HasAlpha(&alpha)) && alpha;
    }
    ComPtr<IWICComponentInfo> info;
    ComPtr<IWICPixelFormatInfo2> pixel;
    BOOL alpha = FALSE;
    return SUCCEEDED(f->CreateComponentInfo(format, &info)) && SUCCEEDED(info.As(&pixel)) &&
        SUCCEEDED(pixel->SupportsTransparency(&alpha)) && alpha;
}

std::vector<BYTE> ReadAll(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    LARGE_INTEGER size = {};
    if (h == INVALID_HANDLE_VALUE) Check(HRESULT_FROM_WIN32(GetLastError()), L"画像を読めません");
    std::vector<BYTE> data;
    DWORD read = 0;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < 0x7fffffff;
    if (ok) {
        data.resize((size_t)size.QuadPart);
        ok = ReadFile(h, data.data(), (DWORD)data.size(), &read, nullptr) && read == data.size();
    }
    CloseHandle(h);
    if (!ok) throw ImageError{L"画像を読めません"};
    return data;
}

bool IsWebp(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char head[12] = {};
    DWORD read = 0;
    const bool ok = ReadFile(h, head, 12, &read, nullptr) && read == 12;
    CloseHandle(h);
    return ok && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WEBP", 4);
}

// EXIFのIFD0から向きだけを読む。
int ExifOrientation(const BYTE* p, size_t n) {
    if (n >= 6 && !memcmp(p, "Exif\0\0", 6)) { p += 6; n -= 6; }
    if (n < 8) return 1;
    const bool big = p[0] == 'M';
    auto u16 = [&](size_t o) { return o + 2 > n ? 0u : big ? p[o] << 8 | p[o + 1] : p[o + 1] << 8 | p[o]; };
    auto u32 = [&](size_t o) { return big ? (size_t)u16(o) << 16 | u16(o + 2) : (size_t)u16(o + 2) << 16 | u16(o); };
    const size_t ifd = u32(4);
    if (ifd > n) return 1;
    for (unsigned i = 0, count = u16(ifd); i < count; ++i) {
        const size_t entry = ifd + 2 + (size_t)i * 12;
        if (entry + 12 > n) break;
        if (u16(entry) == 274) { const int v = (int)u16(entry + 8); return v >= 1 && v <= 8 ? v : 1; }
    }
    return 1;
}

struct WebpFile {
    std::vector<BYTE> data;
    WebPBitstreamFeatures info;
    int orientation = 1;
    std::vector<BYTE> icc;

    explicit WebpFile(const std::wstring& path) : data(ReadAll(path)) {
        if (WebPGetFeatures(data.data(), data.size(), &info) != VP8_STATUS_OK) throw ImageError{L"WebPを読めません"};
        if (info.has_animation) throw ImageError{L"アニメーションWebPには対応していません"};
        const WebPData raw = {data.data(), data.size()};
        std::unique_ptr<WebPDemuxer, void (*)(WebPDemuxer*)> demux(WebPDemux(&raw), WebPDemuxDelete);
        WebPChunkIterator chunk;
        if (demux && WebPDemuxGetChunk(demux.get(), "EXIF", 1, &chunk)) {
            orientation = ExifOrientation(chunk.chunk.bytes, chunk.chunk.size);
            WebPDemuxReleaseChunkIterator(&chunk);
        }
        if (demux && WebPDemuxGetChunk(demux.get(), "ICCP", 1, &chunk)) {
            icc.assign(chunk.chunk.bytes, chunk.chunk.bytes + chunk.chunk.size);
            WebPDemuxReleaseChunkIterator(&chunk);
        }
    }
};

void WriteAll(const std::wstring& path, const BYTE* data, size_t size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    const bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, data, (DWORD)size, &written, nullptr) && written == size;
    const DWORD error = GetLastError();
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!ok) throw ImageError{L"保存先に書き込めません：" + WindowsError(error)};
}

ComPtr<IWICBitmapSource> Convert(IWICBitmapSource* source, REFWICPixelFormatGUID format) {
    ComPtr<IWICBitmapSource> result;
    Check(WICConvertBitmapSource(format, source, &result), L"画像形式を変換できません");
    return result;
}

// 中止されたら空を返す。
std::vector<BYTE> EncodeWebp(IWICBitmapSource* source, const std::vector<BYTE>& icc, const std::atomic<bool>* cancel) {
    UINT w = 0, h = 0;
    WICPixelFormatGUID format;
    Check(source->GetSize(&w, &h), L"保存できません");
    Check(source->GetPixelFormat(&format), L"保存できません");
    const bool alpha = IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA);
    const UINT stride = (w * (alpha ? 4 : 3) + 3) & ~3u;
    WebPConfig config;
    WebPPicture picture;
    if (!WebPConfigInit(&config) || !WebPConfigLosslessPreset(&config, 6) || !WebPPictureInit(&picture)) throw ImageError{L"WebPを保存できません"};
    config.exact = 1;          // 透明部分の色も変えない
    config.thread_level = 1;
    picture.use_argb = 1;
    picture.width = (int)w;
    picture.height = (int)h;
    WebPMemoryWriter writer;
    WebPMemoryWriterInit(&writer);
    std::unique_ptr<WebPPicture, void (*)(WebPPicture*)> freePicture(&picture, WebPPictureFree);
    std::unique_ptr<WebPMemoryWriter, void (*)(WebPMemoryWriter*)> freeWriter(&writer, WebPMemoryWriterClear);
    {
        std::vector<BYTE> pixels((size_t)stride * h);
        Check(source->CopyPixels(nullptr, stride, (UINT)pixels.size(), pixels.data()), L"画像を書き出せません");
        if (!(alpha ? WebPPictureImportBGRA : WebPPictureImportBGR)(&picture, pixels.data(), (int)stride)) throw ImageError{L"メモリが足りません"};
    }
    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &writer;
    picture.user_data = const_cast<std::atomic<bool>*>(cancel);
    if (cancel) picture.progress_hook = [](int, const WebPPicture* p) { return (int)!*(const std::atomic<bool>*)p->user_data; };
    const bool encoded = WebPEncode(&config, &picture);
    if (cancel && *cancel) return {};
    if (!encoded) throw ImageError{L"WebPを保存できません（" + std::to_wstring(picture.error_code) + L"）"};

    WebPData output = {writer.mem, writer.size};
    WebPData assembled = {nullptr, 0};
    if (!icc.empty()) {
        std::unique_ptr<WebPMux, void (*)(WebPMux*)> mux(WebPMuxCreate(&output, 0), WebPMuxDelete);
        const WebPData profile = {icc.data(), icc.size()};
        if (!mux || WebPMuxSetChunk(mux.get(), "ICCP", &profile, 0) != WEBP_MUX_OK || WebPMuxAssemble(mux.get(), &assembled) != WEBP_MUX_OK)
            throw ImageError{L"WebPに色プロファイルを付けられません"};
        output = assembled;
    }
    std::unique_ptr<WebPData, void (*)(WebPData*)> freeAssembled(&assembled, WebPDataClear);
    return {output.bytes, output.bytes + output.size};
}

void AvifCheck(avifResult r) {
    if (r == AVIF_RESULT_OUT_OF_MEMORY) throw ImageError{L"メモリが足りません"};
    if (r != AVIF_RESULT_OK) throw ImageError{L"AVIFを保存できません（" + std::to_wstring((int)r) + L"）"};
}

// 色を間引かない4:4:4・10bitの非可逆。画質値の根拠は docs/avif.md。中止されたら空を返す。
std::vector<BYTE> EncodeAvif(IWICBitmapSource* source, const std::vector<BYTE>& icc, const std::atomic<bool>* cancel) {
    UINT w = 0, h = 0;
    WICPixelFormatGUID format;
    Check(source->GetSize(&w, &h), L"保存できません");
    Check(source->GetPixelFormat(&format), L"保存できません");
    const bool alpha = IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA);
    std::shared_ptr<avifImage> image(avifImageCreate(w, h, 10, AVIF_PIXEL_FORMAT_YUV444), [](avifImage* i) { if (i) avifImageDestroy(i); });
    if (!image) throw ImageError{L"メモリが足りません"};
    image->yuvRange = AVIF_RANGE_FULL;
    image->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_BT601;
    if (icc.empty()) {   // 色プロファイルがあれば、色はそちらに従わせる
        image->colorPrimaries = AVIF_COLOR_PRIMARIES_SRGB;
        image->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
    } else AvifCheck(avifImageSetProfileICC(image.get(), icc.data(), icc.size()));
    {
        avifRGBImage rgb;
        avifRGBImageSetDefaults(&rgb, image.get());
        rgb.depth = 8;
        rgb.format = alpha ? AVIF_RGB_FORMAT_BGRA : AVIF_RGB_FORMAT_BGR;
        rgb.rowBytes = (w * (alpha ? 4 : 3) + 3) & ~3u;
        std::vector<BYTE> pixels((size_t)rgb.rowBytes * h);
        Check(source->CopyPixels(nullptr, rgb.rowBytes, (UINT)pixels.size(), pixels.data()), L"画像を書き出せません");
        rgb.pixels = pixels.data();
        AvifCheck(avifImageRGBToYUV(image.get(), &rgb));
    }
    // libaomには途中で止める手段がない。別スレッドで動かし、中止のときは結果を捨てる約束にして先に戻る。
    const auto abandoned = std::make_shared<std::atomic<bool>>(false);
    std::packaged_task<std::vector<BYTE>()> encode([image, abandoned]() -> std::vector<BYTE> {
        static std::mutex& one = *new std::mutex;   // 捨てた処理がまだ動いていたら、メモリを二重に使わないよう終わるのを待つ
        std::lock_guard<std::mutex> hold(one);
        if (*abandoned) return {};
        std::unique_ptr<avifEncoder, void (*)(avifEncoder*)> encoder(avifEncoderCreate(), avifEncoderDestroy);
        avifRWData data = AVIF_DATA_EMPTY;
        std::unique_ptr<avifRWData, void (*)(avifRWData*)> freeData(&data, avifRWDataFree);
        if (!encoder) throw ImageError{L"メモリが足りません"};
        encoder->quality = 98;
        encoder->qualityAlpha = AVIF_QUALITY_LOSSLESS;
        encoder->speed = 6;
        encoder->autoTiling = AVIF_TRUE;
        encoder->maxThreads = (int)std::max(1u, std::thread::hardware_concurrency());
        AvifCheck(avifEncoderWrite(encoder.get(), image.get(), &data));
        return {data.data, data.data + data.size};
    });
    image.reset();
    auto result = encode.get_future();
    std::thread(std::move(encode)).detach();
    while (result.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
        if (cancel && *cancel) { *abandoned = true; return {}; }
    return result.get();
}

std::wstring FileSize(size_t bytes) {
    wchar_t s[32];
    swprintf(s, 32, bytes < 1000000 ? L"%.0fKB" : L"%.1fMB", bytes < 1000000 ? std::max(1.0, bytes / 1e3) : bytes / 1e6);
    return s;
}

// AVIFと可逆WebPを両方メモリ上に作り、小さい方だけをファイルに書く。片方しか作れなければそれを残す。
Saved SaveSmaller(IWICBitmapSource* source, const std::wstring& path, const std::vector<BYTE>& icc, const std::atomic<bool>* cancel) {
    struct Try { Format format; const wchar_t* name; std::vector<BYTE> data; std::wstring error; } tries[] = {{Format::Avif, L"AVIF", {}, L""}, {Format::Webp, L"WebP", {}, L""}};
    Size size;
    Check(source->GetSize(&size.w, &size.h), L"保存できません");
    for (Try& t : tries) {
        try {
            if (t.format == Format::Webp && std::max(size.w, size.h) > WebpMaxEdge) throw ImageError{L"1辺16383pxまで"};
            t.data = t.format == Format::Webp ? EncodeWebp(source, icc, cancel) : EncodeAvif(source, icc, cancel);
        } catch (const ImageError& e) { t.error = e.message; }
        catch (const std::exception&) { t.error = L"メモリ不足などの内部エラー"; }
        if (cancel && *cancel) return {t.format, L""};
    }
    const bool webp = tries[0].data.empty() || (!tries[1].data.empty() && tries[1].data.size() < tries[0].data.size());
    const Try &best = tries[webp], &other = tries[!webp];
    if (best.data.empty()) throw ImageError{L"AVIF（" + tries[0].error + L"）、WebP（" + tries[1].error + L"）とも保存できません"};
    WriteAll(path, best.data.data(), best.data.size());
    return {best.format, best.name + (L" " + FileSize(best.data.size())) + L"（" + other.name +
        (other.data.empty() ? L"は作れません：" + other.error : L"は" + FileSize(other.data.size())) + L"）"};
}

void Save(IWICImagingFactory* f, IWICBitmapSource* source, const std::wstring& path, Format kind, const std::vector<BYTE>& icc, const std::atomic<bool>* cancel = nullptr) {
    if (kind == Format::Webp || kind == Format::Avif) {
        const auto data = (kind == Format::Webp ? EncodeWebp : EncodeAvif)(source, icc, cancel);
        if (!data.empty()) WriteAll(path, data.data(), data.size());
        return;
    }
    const bool jpeg = kind == Format::Jpeg;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    Check(f->CreateStream(&stream), L"保存できません");
    Check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), L"保存先に書き込めません");
    Check(f->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &encoder), L"保存できません");
    Check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), L"保存できません");
    Check(encoder->CreateNewFrame(&frame, &options), L"保存できません");
    if (jpeg) {
        PROPBAG2 name[2] = {};
        VARIANT value[2] = {};
        name[0].pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        value[0].vt = VT_R4; value[0].fltVal = 0.95f;
        name[1].pstrName = const_cast<LPOLESTR>(L"JpegYCrCbSubsampling");
        value[1].vt = VT_UI1; value[1].bVal = WICJpegYCrCbSubsampling444;
        Check(options->Write(2, name, value), L"JPEGの品質を設定できません");
    }
    Check(frame->Initialize(options.Get()), L"保存できません");
    UINT w = 0, h = 0;
    WICPixelFormatGUID wanted, actual;
    Check(source->GetSize(&w, &h), L"保存できません");
    Check(source->GetPixelFormat(&wanted), L"保存できません");
    actual = wanted;
    Check(frame->SetSize(w, h), L"保存できません");
    Check(frame->SetPixelFormat(&actual), L"保存できません");
    if (!IsEqualGUID(wanted, actual)) throw ImageError{L"保存形式が画像に対応していません"};
    ComPtr<IWICColorContext> profile;   // 付けられなくても画像自体は有効
    if (!icc.empty() && SUCCEEDED(f->CreateColorContext(&profile)) && SUCCEEDED(profile->InitializeFromMemory(icc.data(), (UINT)icc.size())))
        frame->SetColorContexts(1, profile.GetAddressOf());
    Check(frame->WriteSource(source, nullptr), L"画像を書き出せません");
    Check(frame->Commit(), L"画像を書き出せません");
    Check(encoder->Commit(), L"画像を書き出せません");
}

// RGB画像に埋め込まれたICCプロファイルだけを引き継ぐ。
std::vector<BYTE> Profile(IWICImagingFactory* f, IWICBitmapFrameDecode* frame) {
    WICPixelFormatGUID format;
    if (FAILED(frame->GetPixelFormat(&format))) return {};
    bool rgb = false;
    for (const GUID& g : {GUID_WICPixelFormat24bppBGR, GUID_WICPixelFormat24bppRGB, GUID_WICPixelFormat32bppBGR, GUID_WICPixelFormat32bppBGRA,
                          GUID_WICPixelFormat32bppRGBA, GUID_WICPixelFormat48bppRGB, GUID_WICPixelFormat64bppRGBA})
        rgb = rgb || IsEqualGUID(g, format);
    ComPtr<IWICColorContext> context;
    UINT count = 0;
    WICColorContextType type;
    if (!rgb || FAILED(f->CreateColorContext(&context)) ||
        FAILED(frame->GetColorContexts(1, context.GetAddressOf(), &count)) || !count ||
        FAILED(context->GetType(&type)) || type != WICColorContextProfile ||
        FAILED(context->GetProfileBytes(0, nullptr, &count)) || !count) return {};
    std::vector<BYTE> icc(count);
    if (FAILED(context->GetProfileBytes(count, icc.data(), &count))) icc.clear();
    return icc;
}

struct Loaded {
    ComPtr<IWICBitmapSource> source;   // 24bppBGRか32bppBGRA
    int orientation = 1;
    bool alpha = false;
};

Loaded Load(IWICImagingFactory* f, const std::wstring& path) {
    Loaded r;
    if (IsWebp(path)) {
        WebpFile webp(path);
        const int w = webp.info.width, h = webp.info.height;
        r.orientation = webp.orientation;
        r.alpha = webp.info.has_alpha;
        ComPtr<IWICBitmap> bitmap;
        Check(f->CreateBitmap((UINT)w, (UINT)h, r.alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR, WICBitmapCacheOnLoad, &bitmap), L"画像を読めません");
        ComPtr<IWICBitmapLock> lock;
        const WICRect all = {0, 0, w, h};
        UINT stride = 0, size = 0;
        BYTE* pixels = nullptr;
        Check(bitmap->Lock(&all, WICBitmapLockWrite, &lock), L"画像を読めません");
        Check(lock->GetStride(&stride), L"画像を読めません");
        Check(lock->GetDataPointer(&size, &pixels), L"画像を読めません");
        if (!(r.alpha ? WebPDecodeBGRAInto : WebPDecodeBGRInto)(webp.data.data(), webp.data.size(), pixels, size, (int)stride)) throw ImageError{L"WebPを読めません"};
        r.source = bitmap;
        return r;
    }
    auto frame = Open(f, path);
    r.orientation = Orientation(frame.Get());
    r.alpha = Transparent(f, frame.Get());
    r.source = Convert(frame.Get(), r.alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR);
    return r;
}

// EXIFの向きに従って画素を回す。
ComPtr<IWICBitmapSource> Upright(IWICImagingFactory* f, const Loaded& image) {
    auto source = image.source;
    // EXIFの向き → 右回転、続けて左右反転。合成指定は適用順が紛らわしいので1段ずつ行う。
    static const struct { WICBitmapTransformOptions turn; bool flip; } steps[] = {
        {WICBitmapTransformRotate0, false}, {WICBitmapTransformRotate0, false}, {WICBitmapTransformRotate0, true},
        {WICBitmapTransformRotate180, false}, {WICBitmapTransformRotate180, true}, {WICBitmapTransformRotate90, true},
        {WICBitmapTransformRotate90, false}, {WICBitmapTransformRotate270, true}, {WICBitmapTransformRotate270, false}};
    const auto step = steps[image.orientation];
    for (auto option : {step.turn, step.flip ? WICBitmapTransformFlipHorizontal : WICBitmapTransformRotate0}) {
        if (option == WICBitmapTransformRotate0) continue;
        ComPtr<IWICBitmap> cached;   // 回転はランダムアクセスになるため先に展開する
        ComPtr<IWICBitmapFlipRotator> rotator;
        Check(f->CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad, &cached), L"画像を読めません");
        Check(f->CreateBitmapFlipRotator(&rotator), L"画像を回転できません");
        Check(rotator->Initialize(cached.Get(), option), L"画像を回転できません");
        source = rotator;
    }
    return source;
}

ComPtr<IWICBitmapSource> Resize(IWICImagingFactory* f, ComPtr<IWICBitmapSource> source, bool alpha, Size size) {
    // 透明部分の色がにじまないよう、乗算済みアルファで縮小する。
    source = Convert(source.Get(), alpha ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat24bppBGR);
    ComPtr<IWICBitmapScaler> scaler;
    Check(f->CreateBitmapScaler(&scaler), L"画像を縮小できません");
    Check(scaler->Initialize(source.Get(), size.w, size.h, HighQualityCubic), L"画像を縮小できません");
    return scaler;
}
}

std::wstring WindowsError(DWORD code) {
    wchar_t text[512] = {};
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, text, 512, nullptr);
    while (n && (text[n - 1] == L'\r' || text[n - 1] == L'\n')) text[--n] = 0;
    wchar_t number[24];
    swprintf(number, 24, L"0x%08lX", code);
    return n ? std::wstring(text) + L" (" + number + L")" : number;
}

Size ReadSize(const std::wstring& path) {
    Size s;
    int orientation = 1;
    if (IsWebp(path)) {
        WebpFile webp(path);
        s = {(unsigned)webp.info.width, (unsigned)webp.info.height};
        orientation = webp.orientation;
    } else {
        auto f = Factory();
        auto frame = Open(f.Get(), path);
        Check(frame->GetSize(&s.w, &s.h), L"画像を読めません");
        orientation = Orientation(frame.Get());
    }
    if (!s.w || !s.h) throw ImageError{L"画像の大きさが不正です"};
    if (orientation >= 5) std::swap(s.w, s.h);
    return s;
}

bool HasAlpha(const std::wstring& path) {
    if (IsWebp(path)) return WebpFile(path).info.has_alpha;
    auto f = Factory();
    return Transparent(f.Get(), Open(f.Get(), path).Get());
}

void Normalize(const std::wstring& in, const std::wstring& png) {
    auto f = Factory();
    Save(f.Get(), Upright(f.Get(), Load(f.Get(), in)).Get(), png, Format::Png, {});
}

std::vector<BYTE> ReadPixels(const std::wstring& path, Size& size) {
    auto f = Factory();
    auto source = Convert(Load(f.Get(), path).source.Get(), GUID_WICPixelFormat32bppBGRA);
    Check(source->GetSize(&size.w, &size.h), L"画像を読めません");
    std::vector<BYTE> pixels((size_t)size.w * size.h * 4);
    Check(source->CopyPixels(nullptr, size.w * 4, (UINT)pixels.size(), pixels.data()), L"画像を読めません");
    return pixels;
}

void WritePixels(const std::wstring& png, Size size, const std::vector<BYTE>& pixels, bool alpha) {
    auto f = Factory();
    ComPtr<IWICBitmap> bitmap;
    Check(f->CreateBitmapFromMemory(size.w, size.h, GUID_WICPixelFormat32bppBGRA, size.w * 4, (UINT)pixels.size(), const_cast<BYTE*>(pixels.data()), &bitmap), L"画像を書き出せません");
    Save(f.Get(), Convert(bitmap.Get(), alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR).Get(), png, Format::Png, {});
}

Saved SaveFinal(const std::wstring& in, const std::wstring& out, Size size, Format format, const std::wstring& original, const std::atomic<bool>* cancel) {
    auto f = Factory();
    const Loaded image = Load(f.Get(), in);
    Size now;
    Check(image.source->GetSize(&now.w, &now.h), L"拡大結果を読めません");
    auto source = now == size ? image.source : Resize(f.Get(), image.source, image.alpha, size);
    source = Convert(source.Get(), image.alpha && format != Format::Jpeg ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR);
    const auto icc = IsWebp(original) ? WebpFile(original).icc : Profile(f.Get(), Open(f.Get(), original).Get());
    if (format == Format::Smaller) return SaveSmaller(source.Get(), out, icc, cancel);
    Save(f.Get(), source.Get(), out, format, icc, cancel);
    return {format, L""};
}

std::vector<BYTE> Thumbnail(const std::wstring& path, unsigned edge, Size& size) {
    auto f = Factory();
    const Loaded image = Load(f.Get(), path);
    Size now;
    Check(image.source->GetSize(&now.w, &now.h), L"画像を読めません");
    const double scale = std::min(1.0, (double)edge / std::max(now.w, now.h));
    size = {std::max(1u, (unsigned)(now.w * scale + 0.5)), std::max(1u, (unsigned)(now.h * scale + 0.5))};
    Loaded small = image;
    if (!(now == size)) small.source = Resize(f.Get(), image.source, image.alpha, size);
    auto source = Convert(Upright(f.Get(), small).Get(), GUID_WICPixelFormat32bppPBGRA);
    Check(source->GetSize(&size.w, &size.h), L"画像を読めません");
    std::vector<BYTE> pixels((size_t)size.w * size.h * 4);
    Check(source->CopyPixels(nullptr, size.w * 4, (UINT)pixels.size(), pixels.data()), L"画像を読めません");
    for (size_t i = 0; i < pixels.size(); i += 4)
        for (int c = 0; c < 3; ++c) pixels[i + c] = (BYTE)std::min(255, pixels[i + c] + 255 - pixels[i + 3]);
    return pixels;
}

bool IsBlack(const std::wstring& path, int threshold) {
    auto f = Factory();
    auto source = Convert(Load(f.Get(), path).source.Get(), GUID_WICPixelFormat32bppBGRA);
    UINT w = 0, h = 0;
    Check(source->GetSize(&w, &h), L"画像を検査できません");
    const UINT step = 32;
    std::vector<BYTE> rows((size_t)w * 4 * step);
    for (UINT y = 0; y < h; y += step) {   // 普通の画像は最初の数行で判定が終わる
        const UINT n = std::min(step, h - y);
        WICRect rect = {0, (INT)y, (INT)w, (INT)n};
        Check(source->CopyPixels(&rect, w * 4, (UINT)((size_t)w * 4 * n), rows.data()), L"画像を検査できません");
        for (size_t i = 0; i < (size_t)w * n * 4; i += 4)
            if (rows[i + 3] && (rows[i] > threshold || rows[i + 1] > threshold || rows[i + 2] > threshold)) return false;
    }
    return true;
}
