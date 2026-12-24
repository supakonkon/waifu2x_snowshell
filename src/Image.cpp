#include "Image.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <vector>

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

ComPtr<IWICBitmapSource> Convert(IWICBitmapSource* source, REFWICPixelFormatGUID format) {
    ComPtr<IWICBitmapSource> result;
    Check(WICConvertBitmapSource(format, source, &result), L"画像形式を変換できません");
    return result;
}

void Save(IWICImagingFactory* f, IWICBitmapSource* source, const std::wstring& path, bool jpeg, IWICColorContext* profile) {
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
    if (profile) frame->SetColorContexts(1, &profile);   // 付けられなくても画像自体は有効
    Check(frame->WriteSource(source, nullptr), L"画像を書き出せません");
    Check(frame->Commit(), L"画像を書き出せません");
    Check(encoder->Commit(), L"画像を書き出せません");
}

// RGB画像に埋め込まれたICCプロファイルだけを引き継ぐ。
ComPtr<IWICColorContext> Profile(IWICImagingFactory* f, IWICBitmapFrameDecode* frame) {
    WICPixelFormatGUID format;
    if (FAILED(frame->GetPixelFormat(&format))) return nullptr;
    bool rgb = false;
    for (const GUID& g : {GUID_WICPixelFormat24bppBGR, GUID_WICPixelFormat24bppRGB, GUID_WICPixelFormat32bppBGR, GUID_WICPixelFormat32bppBGRA,
                          GUID_WICPixelFormat32bppRGBA, GUID_WICPixelFormat48bppRGB, GUID_WICPixelFormat64bppRGBA})
        rgb = rgb || IsEqualGUID(g, format);
    ComPtr<IWICColorContext> context;
    UINT count = 0;
    WICColorContextType type;
    if (!rgb || FAILED(f->CreateColorContext(&context)) ||
        FAILED(frame->GetColorContexts(1, context.GetAddressOf(), &count)) || !count ||
        FAILED(context->GetType(&type)) || type != WICColorContextProfile) return nullptr;
    return context;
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
    auto f = Factory();
    auto frame = Open(f.Get(), path);
    Size s;
    Check(frame->GetSize(&s.w, &s.h), L"画像を読めません");
    if (!s.w || !s.h) throw ImageError{L"画像の大きさが不正です"};
    if (Orientation(frame.Get()) >= 5) std::swap(s.w, s.h);
    return s;
}

bool HasAlpha(const std::wstring& path) {
    auto f = Factory();
    return Transparent(f.Get(), Open(f.Get(), path).Get());
}

void Normalize(const std::wstring& in, const std::wstring& png) {
    auto f = Factory();
    auto frame = Open(f.Get(), in);
    auto source = Convert(frame.Get(), Transparent(f.Get(), frame.Get()) ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR);
    // EXIFの向き → 右回転、続けて左右反転。合成指定は適用順が紛らわしいので1段ずつ行う。
    static const struct { WICBitmapTransformOptions turn; bool flip; } steps[] = {
        {WICBitmapTransformRotate0, false}, {WICBitmapTransformRotate0, false}, {WICBitmapTransformRotate0, true},
        {WICBitmapTransformRotate180, false}, {WICBitmapTransformRotate180, true}, {WICBitmapTransformRotate90, true},
        {WICBitmapTransformRotate90, false}, {WICBitmapTransformRotate270, true}, {WICBitmapTransformRotate270, false}};
    const auto step = steps[Orientation(frame.Get())];
    for (auto option : {step.turn, step.flip ? WICBitmapTransformFlipHorizontal : WICBitmapTransformRotate0}) {
        if (option == WICBitmapTransformRotate0) continue;
        ComPtr<IWICBitmap> cached;   // 回転はランダムアクセスになるため先に展開する
        ComPtr<IWICBitmapFlipRotator> rotator;
        Check(f->CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad, &cached), L"画像を読めません");
        Check(f->CreateBitmapFlipRotator(&rotator), L"画像を回転できません");
        Check(rotator->Initialize(cached.Get(), option), L"画像を回転できません");
        source = rotator;
    }
    Save(f.Get(), source.Get(), png, false, nullptr);
}

void SaveFinal(const std::wstring& in, const std::wstring& out, Size size, bool jpeg, const std::wstring& original) {
    auto f = Factory();
    auto frame = Open(f.Get(), in);
    const bool alpha = Transparent(f.Get(), frame.Get());
    Size now;
    Check(frame->GetSize(&now.w, &now.h), L"拡大結果を読めません");
    ComPtr<IWICBitmapSource> source = frame;
    if (!(now == size)) {
        // 透明部分の色がにじまないよう、乗算済みアルファで縮小する。
        source = Convert(source.Get(), alpha ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat24bppBGR);
        ComPtr<IWICBitmapScaler> scaler;
        Check(f->CreateBitmapScaler(&scaler), L"画像を縮小できません");
        Check(scaler->Initialize(source.Get(), size.w, size.h, HighQualityCubic), L"画像を縮小できません");
        source = scaler;
    }
    source = Convert(source.Get(), alpha && !jpeg ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR);
    auto originalFrame = Open(f.Get(), original);
    Save(f.Get(), source.Get(), out, jpeg, Profile(f.Get(), originalFrame.Get()).Get());
}

bool IsBlack(const std::wstring& path, int threshold) {
    auto f = Factory();
    auto source = Convert(Open(f.Get(), path).Get(), GUID_WICPixelFormat32bppBGRA);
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
