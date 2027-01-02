#include "Image.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>
#include <avif/avif.h>
#include <cmath>
#include <cstring>
#include <functional>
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

// 先頭の最大4096バイト。読めなければ空
std::vector<BYTE> Head(const std::wstring& path) {
    std::vector<BYTE> head(4096);
    DWORD read = 0;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) { if (!ReadFile(h, head.data(), (DWORD)head.size(), &read, nullptr)) read = 0; CloseHandle(h); }
    head.resize(read);
    return head;
}

bool IsWebp(const std::wstring& path) {
    const auto head = Head(path);
    return head.size() >= 12 && !memcmp(head.data(), "RIFF", 4) && !memcmp(head.data() + 8, "WEBP", 4);
}

bool IsAvif(const std::wstring& path) {
    const auto head = Head(path);
    const avifROData raw = {head.data(), head.size()};
    return avifPeekCompatibleFileType(&raw);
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

// 色空間の番号（CICP）を、ほかの形式にも付けられるICCプロファイル（v2、行列とカーブ）に直す。sRGBと同じなら空。
std::vector<BYTE> ProfileFromCicp(avifColorPrimaries primaries, avifTransferCharacteristics transfer) {
    // BT.709などの伝達特性は、一般の表示ソフトにならってsRGBとみなす
    const double gamma = transfer == AVIF_TRANSFER_CHARACTERISTICS_BT470M ? 2.2 : transfer == AVIF_TRANSFER_CHARACTERISTICS_BT470BG ? 2.8 : transfer == AVIF_TRANSFER_CHARACTERISTICS_LINEAR ? 1.0 : 0;
    float p[8], srgb[8];
    avifColorPrimariesGetValues(primaries, p);   // 知らない番号と未指定はsRGBと同じ値が返る
    avifColorPrimariesGetValues(AVIF_COLOR_PRIMARIES_SRGB, srgb);
    if (!gamma && !memcmp(p, srgb, sizeof(p))) return {};
    for (int c = 0; c < 4; ++c) if (p[c * 2 + 1] <= 0) return {};   // XYZ（10番）は原色のyが0で、下の計算ができない
    using Row = double[3];
    // 原色と白色点のXYZを、ICCの基準のD50にBradford変換で合わせてから、原色の強さを求める
    static const double bradford[3][3] = {{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}};
    static const double d50[3] = {0.9642, 1.0, 0.8249};
    auto det = [](const Row* m) { return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]); };
    auto solve = [&](const Row* m, const double* v, double* x) {
        for (int c = 0; c < 3; ++c) {
            double t[3][3];
            for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) t[i][j] = j == c ? v[i] : m[i][j];
            x[c] = det(t) / det(m);
        }
    };
    auto apply = [](const Row* m, const double* v, double* x) { for (int i = 0; i < 3; ++i) x[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2]; };
    double xyz[4][3], white[3], target[3], colorant[3][3], strength[3];
    for (int c = 0; c < 4; ++c) { xyz[c][0] = p[c * 2] / p[c * 2 + 1]; xyz[c][1] = 1; xyz[c][2] = (1 - p[c * 2] - p[c * 2 + 1]) / p[c * 2 + 1]; }
    apply(bradford, xyz[3], white);
    apply(bradford, d50, target);
    for (int c = 0; c < 3; ++c) {
        double cone[3], adapted[3];
        apply(bradford, xyz[c], cone);
        for (int i = 0; i < 3; ++i) cone[i] *= target[i] / white[i];
        solve(bradford, cone, adapted);
        for (int i = 0; i < 3; ++i) colorant[i][c] = adapted[i];
    }
    solve(colorant, d50, strength);

    std::vector<BYTE> icc(128 + 4 + 9 * 12);
    auto u16 = [&](unsigned v) { icc.push_back((BYTE)(v >> 8)); icc.push_back((BYTE)v); };
    auto u32 = [&](unsigned v) { u16(v >> 16); u16(v & 0xffff); };
    auto text = [&](const char* t) { icc.insert(icc.end(), t, t + strlen(t)); };
    auto put = [&](size_t at, unsigned v) { for (int i = 0; i < 4; ++i) icc[at + i] = (BYTE)(v >> (24 - i * 8)); };
    auto name = [&](size_t at, const char* t) { memcpy(&icc[at], t, 4); };
    unsigned tags = 0;
    auto tag = [&](const char* t, size_t from) { const size_t at = 132 + tags++ * 12; name(at, t); put(at + 4, (unsigned)from); put(at + 8, (unsigned)(icc.size() - from)); };
    auto point = [&](const char* t, double x, double y, double z) {
        const size_t from = icc.size();
        text("XYZ "); u32(0);
        for (double v : {x, y, z}) u32((unsigned)(int)std::floor(v * 65536 + 0.5));
        tag(t, from);
    };
    size_t from = icc.size();
    text("desc"); u32(0); u32(5); text("CICP"); icc.resize(icc.size() + 1 + 4 + 4 + 2 + 1 + 67 + 1);   // 最後の1は4の倍数にそろえる余白
    tag("desc", from);
    from = icc.size();
    text("text"); u32(0); text("CC0"); icc.push_back(0);
    tag("cprt", from);
    point("wtpt", d50[0], d50[1], d50[2]);
    const char* colors[] = {"rXYZ", "gXYZ", "bXYZ"};
    for (int c = 0; c < 3; ++c) point(colors[c], colorant[0][c] * strength[c], colorant[1][c] * strength[c], colorant[2][c] * strength[c]);
    from = icc.size();
    text("curv"); u32(0);
    if (gamma) { u32(1); u16((unsigned)(gamma * 256 + 0.5)); u16(0); }
    else {
        u32(1024);
        for (int i = 0; i < 1024; ++i) { const double v = i / 1023.0; u16((unsigned)((v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4)) * 65535 + 0.5)); }
    }
    for (const char* t : {"rTRC", "gTRC", "bTRC"}) tag(t, from);
    put(0, (unsigned)icc.size()); put(8, 0x02100000); put(128, tags);
    name(12, "mntr"); name(16, "RGB "); name(20, "XYZ "); name(36, "acsp");
    for (int i = 0; i < 3; ++i) put(68 + i * 4, (unsigned)(d50[i] * 65536 + 0.5));
    return icc;
}

struct AvifFile {
    std::vector<BYTE> data;
    std::unique_ptr<avifDecoder, void (*)(avifDecoder*)> decoder;
    WICRect crop;           // 切り抜き（clap）。なければ全体
    int orientation = 1;    // 回転（irot）と反転（imir）をEXIFの向きの番号で表したもの

    explicit AvifFile(const std::wstring& path) : data(ReadAll(path)), decoder(avifDecoderCreate(), avifDecoderDestroy) {
        if (!decoder) throw ImageError{L"メモリが足りません"};
        decoder->strictFlags = AVIF_STRICT_DISABLED;   // 必須の情報が欠けた、古いソフトのファイルも読む
        decoder->ignoreExif = decoder->ignoreXMP = AVIF_TRUE;   // 向きはirotとimirが正で、EXIFの向きは見ない決まり
        decoder->maxThreads = (int)std::max(1u, std::thread::hardware_concurrency());
        Check(avifDecoderSetIOMemory(decoder.get(), data.data(), data.size()));
        Check(avifDecoderParse(decoder.get()));
        const avifImage& image = *decoder->image;
        if (decoder->imageCount > 1) throw ImageError{L"アニメーションAVIFには対応していません"};
        if (image.transferCharacteristics == AVIF_TRANSFER_CHARACTERISTICS_PQ || image.transferCharacteristics == AVIF_TRANSFER_CHARACTERISTICS_HLG)
            throw ImageError{L"HDR（PQ・HLG）のAVIFには対応していません"};
        crop = {0, 0, (int)image.width, (int)image.height};
        avifCropRect rect;
        if (image.transformFlags & AVIF_TRANSFORM_CLAP && avifCropRectFromCleanApertureBox(&rect, &image.clap, image.width, image.height, &decoder->diag))
            crop = {(int)rect.x, (int)rect.y, (int)rect.width, (int)rect.height};
        static const int orientations[4][3] = {{1, 4, 2}, {8, 5, 7}, {3, 2, 4}, {6, 7, 5}};   // [左回りの角度][反転なし、上下、左右]
        orientation = orientations[image.transformFlags & AVIF_TRANSFORM_IROT ? image.irot.angle & 3 : 0][image.transformFlags & AVIF_TRANSFORM_IMIR ? 1 + (image.imir.axis & 1) : 0];
    }
    static void Check(avifResult r) {
        if (r == AVIF_RESULT_OUT_OF_MEMORY) throw ImageError{L"メモリが足りません"};
        if (r != AVIF_RESULT_OK) throw ImageError{L"AVIFを読めません（" + std::to_wstring((int)r) + L"）"};
    }
    bool alpha() const { return decoder->alphaPresent; }
    void decode(BYTE* pixels, UINT stride) {
        const unsigned w = decoder->image->width, h = decoder->image->height;
        Check(avifDecoderNextImage(decoder.get()));
        if (decoder->image->width != w || decoder->image->height != h) throw ImageError{L"AVIFの大きさの情報が食い違っています"};
        avifRGBImage rgb;
        avifRGBImageSetDefaults(&rgb, decoder->image);
        rgb.depth = 8;
        rgb.format = alpha() ? AVIF_RGB_FORMAT_BGRA : AVIF_RGB_FORMAT_BGR;
        rgb.maxThreads = decoder->maxThreads;
        rgb.pixels = pixels;
        rgb.rowBytes = stride;
        Check(avifImageYUVToRGB(decoder->image, &rgb));
    }
    std::vector<BYTE> icc() const {
        const avifImage& image = *decoder->image;
        if (!image.icc.size) return ProfileFromCicp(image.colorPrimaries, image.transferCharacteristics);
        if (image.icc.size < 128 || memcmp(image.icc.data + 16, "RGB ", 4)) return {};   // 出力はRGBなので、グレー用は付けられない
        return {image.icc.data, image.icc.data + image.icc.size};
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

// 復号器に直接書き込ませるビットマップ
ComPtr<IWICBitmap> Decode(IWICImagingFactory* f, int w, int h, bool alpha, const std::function<void(BYTE*, UINT, UINT)>& write) {
    ComPtr<IWICBitmap> bitmap;
    Check(f->CreateBitmap((UINT)w, (UINT)h, alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR, WICBitmapCacheOnLoad, &bitmap), L"画像を読めません");
    ComPtr<IWICBitmapLock> lock;
    const WICRect all = {0, 0, w, h};
    UINT stride = 0, size = 0;
    BYTE* pixels = nullptr;
    Check(bitmap->Lock(&all, WICBitmapLockWrite, &lock), L"画像を読めません");
    Check(lock->GetStride(&stride), L"画像を読めません");
    Check(lock->GetDataPointer(&size, &pixels), L"画像を読めません");
    write(pixels, size, stride);
    return bitmap;
}

Loaded Load(IWICImagingFactory* f, const std::wstring& path) {
    Loaded r;
    if (IsWebp(path)) {
        WebpFile webp(path);
        r.orientation = webp.orientation;
        r.alpha = webp.info.has_alpha;
        r.source = Decode(f, webp.info.width, webp.info.height, r.alpha, [&](BYTE* pixels, UINT size, UINT stride) {
            if (!(r.alpha ? WebPDecodeBGRAInto : WebPDecodeBGRInto)(webp.data.data(), webp.data.size(), pixels, size, (int)stride)) throw ImageError{L"WebPを読めません"};
        });
        return r;
    }
    if (IsAvif(path)) {
        AvifFile avif(path);
        r.orientation = avif.orientation;
        r.alpha = avif.alpha();
        ComPtr<IWICBitmapClipper> clipper;
        Check(f->CreateBitmapClipper(&clipper), L"画像を読めません");
        Check(clipper->Initialize(Decode(f, (int)avif.decoder->image->width, (int)avif.decoder->image->height, r.alpha,
            [&](BYTE* pixels, UINT, UINT stride) { avif.decode(pixels, stride); }).Get(), &avif.crop), L"画像を読めません");
        r.source = clipper;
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

std::wstring FromUtf8(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::wstring FileSize(size_t bytes) {
    wchar_t s[32];
    swprintf(s, 32, bytes < 1000000 ? L"%.0fKB" : L"%.1fMB", bytes < 1000000 ? std::max(1.0, bytes / 1e3) : bytes / 1e6);
    return s;
}

Size ReadSize(const std::wstring& path) {
    Size s;
    int orientation = 1;
    if (IsWebp(path)) {
        WebpFile webp(path);
        s = {(unsigned)webp.info.width, (unsigned)webp.info.height};
        orientation = webp.orientation;
    } else if (IsAvif(path)) {
        const AvifFile avif(path);
        s = {(unsigned)avif.crop.Width, (unsigned)avif.crop.Height};
        orientation = avif.orientation;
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
    if (IsAvif(path)) return AvifFile(path).alpha();
    auto f = Factory();
    return Transparent(f.Get(), Open(f.Get(), path).Get());
}

std::vector<BYTE> ReadIcc(const std::wstring& path) {
    if (IsWebp(path)) return WebpFile(path).icc;
    if (IsAvif(path)) return AvifFile(path).icc();
    auto f = Factory();
    return Profile(f.Get(), Open(f.Get(), path).Get());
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
    const auto icc = ReadIcc(original);
    if (format == Format::Smaller) return SaveSmaller(source.Get(), out, icc, cancel);
    Save(f.Get(), source.Get(), out, format, icc, cancel);
    WIN32_FILE_ATTRIBUTE_DATA file = {};
    GetFileAttributesExW(out.c_str(), GetFileExInfoStandard, &file);   // 中止したときはファイルがない
    const wchar_t* name = format == Format::Webp ? L"WebP " : format == Format::Jpeg ? L"JPEG " : format == Format::Avif ? L"AVIF " : L"PNG ";
    return {format, name + FileSize((size_t)file.nFileSizeHigh << 32 | file.nFileSizeLow)};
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

namespace {
// 一辺rの四角で平均する。端は端の画素が続くものとする
void Blur(std::vector<float>& v, Size size, int r) {
    const int w = (int)size.w, h = (int)size.h, a = r / 2, b = r - 1 - a;
    std::vector<float> line(std::max(w, h));
    auto run = [&](float* p, int n, size_t step) {
        for (int i = 0; i < n; ++i) line[i] = p[i * step];
        auto at = [&](int i) { return line[std::min(n - 1, std::max(0, i))]; };
        double sum = 0;
        for (int i = -a; i <= b; ++i) sum += at(i);
        for (int i = 0; i < n; ++i) {
            p[i * step] = (float)(sum / r);
            sum += at(i + b + 1) - at(i - a);
        }
    };
    for (int y = 0; y < h; ++y) run(&v[(size_t)y * w], w, 1);
    for (int x = 0; x < w; ++x) run(&v[x], h, w);
}
}

void CutOut(const std::wstring& path, const std::wstring& maskPath, const std::wstring& png, Finish finish, COLORREF color) {
    Size size, other;
    auto pixels = ReadPixels(path, size);
    const std::wstring scaled = png + L".mask.png";
    SaveFinal(maskPath, scaled, size, Format::Png, maskPath);
    auto mask = ReadPixels(scaled, other);
    DeleteFileW(scaled.c_str());
    const size_t count = (size_t)size.w * size.h;
    if (!(other == size) || mask.size() != pixels.size()) throw ImageError{L"マスクの大きさが合いません"};
    // モデルは、はっきりした前景にも255ではなく254を、背景にも0でない小さな値を返す。両端の5段階を255と0に揃え、間はなだらかにつなぐ
    for (BYTE& b : mask) b = (BYTE)(std::min(245, std::max(0, b - 5)) * 255 / 245);
    std::vector<float> alpha(count);
    for (size_t i = 0; i < count; ++i) alpha[i] = mask[i * 4] / 255.f;
    // 前景の色の推定（Blur-Fusion。BiRefNetの配布元と同じ方法と大きさ）。広い範囲で見当を付け、狭い範囲で直す
    const int edge = (int)std::max(size.w, size.h);
    std::vector<float> front(count), back(count), blurred, f, b;
    for (int c = 0; c < 3; ++c) {
        for (size_t i = 0; i < count; ++i) front[i] = back[i] = pixels[i * 4 + c] / 255.f;
        for (const int r : {std::max(3, edge * 90 / 1024), std::max(3, edge * 6 / 1024)}) {
            blurred = alpha;
            Blur(blurred, size, r);
            f.resize(count), b.resize(count);
            for (size_t i = 0; i < count; ++i) f[i] = front[i] * alpha[i], b[i] = back[i] * (1 - alpha[i]);
            Blur(f, size, r);
            Blur(b, size, r);
            for (size_t i = 0; i < count; ++i) {
                f[i] /= blurred[i] + 1e-5f;
                back[i] = b[i] / (1 - blurred[i] + 1e-5f);
                front[i] = std::min(1.f, std::max(0.f, f[i] + alpha[i] * (pixels[i * 4 + c] / 255.f - alpha[i] * f[i] - (1 - alpha[i]) * back[i])));
            }
        }
        for (size_t i = 0; i < count; ++i) if (mask[i * 4] != 255) pixels[i * 4 + c] = (BYTE)(front[i] * 255 + .5f);
    }
    for (size_t i = 0; i < count; ++i) {
        unsigned a = (pixels[i * 4 + 3] * mask[i * 4] + 127) / 255;
        if (finish == Finish::Hard) a = a < 128 ? 0 : 255;
        if (finish == Finish::Fill) {
            const BYTE fill[] = {GetBValue(color), GetGValue(color), GetRValue(color)};
            for (int c = 0; c < 3; ++c) pixels[i * 4 + c] = (BYTE)((pixels[i * 4 + c] * a + fill[c] * (255 - a) + 127) / 255);
            a = 255;
        }
        pixels[i * 4 + 3] = (BYTE)a;
        if (!a) pixels[i * 4] = pixels[i * 4 + 1] = pixels[i * 4 + 2] = 0;   // 見えない色を残さない
    }
    WritePixels(png, size, pixels, finish != Finish::Fill);
}

namespace {
// ICCプロファイルの説明（desc）。v2はASCII、v4はUTF-16
std::wstring ProfileName(const std::vector<BYTE>& icc) {
    auto u32 = [&](size_t o) { return o + 4 > icc.size() ? (size_t)0 : (size_t)icc[o] << 24 | (size_t)icc[o + 1] << 16 | (size_t)icc[o + 2] << 8 | icc[o + 3]; };
    std::wstring name;
    for (size_t i = 0, count = std::min<size_t>(u32(128), 200); i < count; ++i) {
        const size_t entry = 132 + i * 12, at = u32(entry + 4);
        if (entry + 12 > icc.size()) break;
        if (memcmp(&icc[entry], "desc", 4)) continue;
        if (at + 12 > icc.size()) break;
        if (!memcmp(&icc[at], "desc", 4)) {
            for (size_t k = 0, n = u32(at + 8); k < n && at + 12 + k < icc.size() && icc[at + 12 + k]; ++k) name += (wchar_t)icc[at + 12 + k];
        } else if (!memcmp(&icc[at], "mluc", 4) && u32(at + 8)) {
            const size_t length = u32(at + 20), from = at + u32(at + 24);
            for (size_t k = 0; k + 1 < length && from + k + 1 < icc.size(); k += 2) name += (wchar_t)(icc[from + k] << 8 | icc[from + k + 1]);
        }
        break;
    }
    if (name.size() > 60) name.resize(60);
    for (wchar_t& c : name) if (c < 32) c = L' ';
    return name.empty() ? L"名前なし" : name;
}

std::wstring Container(IWICImagingFactory* f, const std::wstring& path) {
    ComPtr<IWICBitmapDecoder> decoder;
    GUID format;
    Check(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder), L"画像を読めません");
    Check(decoder->GetContainerFormat(&format), L"画像形式を判定できません");
    return IsEqualGUID(format, GUID_ContainerFormatPng) ? L"PNG（可逆）" : IsEqualGUID(format, GUID_ContainerFormatJpeg) ? L"JPEG（非可逆）" : IsEqualGUID(format, GUID_ContainerFormatBmp) ? L"BMP" :
        IsEqualGUID(format, GUID_ContainerFormatTiff) ? L"TIFF" : IsEqualGUID(format, GUID_ContainerFormatGif) ? L"GIF（256色まで）" : L"その他";
}

// 埋め込まれたICCプロファイル。出力に引き継がない、グレーなどのものも含む
std::vector<BYTE> Embedded(IWICImagingFactory* f, const std::wstring& path) {
    ComPtr<IWICColorContext> context;
    UINT count = 0;
    WICColorContextType type;
    if (FAILED(f->CreateColorContext(&context)) || FAILED(Open(f, path)->GetColorContexts(1, context.GetAddressOf(), &count)) || !count ||
        FAILED(context->GetType(&type)) || type != WICColorContextProfile || FAILED(context->GetProfileBytes(0, nullptr, &count)) || !count) return {};
    std::vector<BYTE> icc(count);
    if (FAILED(context->GetProfileBytes(count, icc.data(), &count))) icc.clear();
    return icc;
}
}

Inspection Inspect(const std::wstring& path, const std::atomic<bool>& cancel) {
    Inspection r;
    auto f = Factory();
    std::vector<BYTE> icc;
    WIN32_FILE_ATTRIBUTE_DATA file = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file)) Check(HRESULT_FROM_WIN32(GetLastError()), L"画像を読めません");
    r.bytes = (size_t)((unsigned long long)file.nFileSizeHigh << 32 | file.nFileSizeLow);
    if (IsWebp(path)) {
        const WebpFile webp(path);
        r.format = webp.info.format == 2 ? L"WebP（可逆）" : webp.info.format == 1 ? L"WebP（非可逆）" : L"WebP";
        icc = webp.icc;
    } else if (IsAvif(path)) {
        const AvifFile avif(path);
        const avifRWData& raw = avif.decoder->image->icc;
        r.format = L"AVIF";   // 可逆かどうかは、ファイルに書かれていない
        if (raw.size) icc.assign(raw.data, raw.data + raw.size);
        else if (!avif.icc().empty()) r.profile = L"AVIFの色空間の番号による指定";
    } else {
        r.format = Container(f.Get(), path);
        icc = Embedded(f.Get(), path);
    }
    if (!icc.empty()) r.profile = ProfileName(icc);

    const Loaded image = Load(f.Get(), path);
    r.orientation = image.orientation;
    r.alpha = image.alpha;
    const auto source = Upright(f.Get(), image);
    Check(source->GetSize(&r.size.w, &r.size.h), L"画像を読めません");
    const size_t step = r.alpha ? 4 : 3, stride = (r.size.w * step + 3) & ~(size_t)3;
    const unsigned rows = 64;
    std::vector<BYTE> pixels(stride * rows);
    unsigned left = r.size.w, top = r.size.h, right = 0, bottom = 0;   // rightとbottomは、範囲の次の画素
    unsigned long long clear = 0, partial = 0;
    for (unsigned y = 0; y < r.size.h && !cancel; y += rows) {   // 透過がなくても、最後まで読めることを確かめる
        const unsigned n = std::min(rows, r.size.h - y);
        const WICRect part = {0, (INT)y, (INT)r.size.w, (INT)n};
        Check(source->CopyPixels(&part, (UINT)stride, (UINT)(stride * n), pixels.data()), L"画像を読めません");
        if (!r.alpha) continue;
        for (unsigned j = 0; j < n; ++j) for (unsigned x = 0; x < r.size.w; ++x) {
            const BYTE a = pixels[j * stride + x * 4 + 3];
            if (!a) { ++clear; continue; }
            partial += a < 255;
            left = std::min(left, x); right = std::max(right, x + 1);
            top = std::min(top, y + j); bottom = std::max(bottom, y + j + 1);
        }
    }
    if (!r.alpha) { left = top = 0; right = r.size.w; bottom = r.size.h; }
    const double all = (double)r.size.w * r.size.h;
    r.clear = clear / all;
    r.partial = partial / all;
    if (right) {
        r.drawn = {right - left, bottom - top};
        const bool touches[] = {top == 0, bottom == r.size.h, left == 0, right == r.size.w};
        std::copy(touches, touches + 4, r.touches);
    }
    return r;
}
