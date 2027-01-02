// Real-ESRGANのCPU処理。公式のrealesrgan-ncnn-vulkanはGPU専用なので、同じモデルをncnnのCPU処理で動かす。
// 使い方: realesrgan-cpu.exe -i 入力.png -o 出力.png -m モデルのフォルダー -n モデル名 -s 倍率 -t 分割
#include <cstdio>
#include <memory>
#include <objbase.h>
#include <net.h>
#include "Image.h"

namespace {
const int Border = 10;   // 分割の周囲に足す画素。公式エンジンと同じ

struct File {
    FILE* f;
    explicit File(const std::wstring& path) : f(_wfopen(path.c_str(), L"rb")) { if (!f) throw ImageError{L"モデルを読めません"}; }
    ~File() { fclose(f); }
};

// 範囲外は公式エンジンと同じく鏡映しにする。1辺が狭い画像では、はみ出した分を端に寄せる
int Mirror(int v, int size) {
    v = size - 1 - std::abs(std::abs(v) - (size - 1));
    return std::min(std::max(v, 0), size - 1);
}

void Run(const std::wstring& in, const std::wstring& out, const std::wstring& model, int scale, int tile) {
    ncnn::Net net;
    File param(model + L".param"), bin(model + L".bin");
    if (net.load_param(param.f) || net.load_model(bin.f)) throw ImageError{L"モデルを読めません"};

    Size size;
    const std::vector<BYTE> source = ReadPixels(in, size);
    const bool alpha = HasAlpha(in);
    const int w = (int)size.w, h = (int)size.h, W = w * scale;
    std::vector<BYTE> result((size_t)W * h * scale * 4, 255);
    const int columns = (w + tile - 1) / tile, rows = (h + tile - 1) / tile;
    for (int n = 0; n < columns * rows; ++n) {
        const int x0 = n % columns * tile, y0 = n / columns * tile;
        const int tw = std::min(tile, w - x0), th = std::min(tile, h - y0);
        ncnn::Mat input(tw + Border * 2, th + Border * 2, 3), output, mask(tw + Border * 2, th + Border * 2, 1), bigMask;
        for (int y = 0; y < input.h; ++y)
            for (int x = 0; x < input.w; ++x) {
                const BYTE* p = &source[((size_t)Mirror(y0 + y - Border, h) * w + Mirror(x0 + x - Border, w)) * 4];
                for (int c = 0; c < 3; ++c) input.channel(c).row(y)[x] = p[2 - c] / 255.f;   // モデルはRGB順
                mask.channel(0).row(y)[x] = p[3];
            }
        ncnn::Extractor extractor = net.create_extractor();
        if (extractor.input("data", input) || extractor.extract("output", output)) throw ImageError{L"CPU処理に失敗しました"};
        if (output.w != input.w * scale || output.h != input.h * scale || output.c != 3) throw ImageError{L"モデルの倍率が合いません"};
        if (alpha) ncnn::resize_bicubic(mask, bigMask, output.w, output.h);
        for (int y = 0; y < th * scale; ++y)
            for (int x = 0; x < tw * scale; ++x) {
                BYTE* p = &result[((size_t)(y0 * scale + y) * W + x0 * scale + x) * 4];
                const int ox = x + Border * scale, oy = y + Border * scale;
                auto byte = [](float v) { return (BYTE)std::min(255.f, std::max(0.f, v + 0.5f)); };
                for (int c = 0; c < 3; ++c) p[2 - c] = byte(output.channel(c).row(oy)[ox] * 255.f);
                if (alpha) p[3] = byte(bigMask.channel(0).row(oy)[ox]);
            }
        fprintf(stderr, "%.2f%%\n", (n + 1) * 100.0 / (columns * rows));
        fflush(stderr);
    }
    WritePixels(out, {(unsigned)W, (unsigned)(h * scale)}, result, alpha);
}
}

int wmain(int argc, wchar_t** argv) {
    std::wstring in, out, folder, name;
    int scale = 4, tile = 128;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring key = argv[i], value = argv[i + 1];
        if (key == L"-i") in = value;
        else if (key == L"-o") out = value;
        else if (key == L"-m") folder = value;
        else if (key == L"-n") name = value;
        else if (key == L"-s") scale = _wtoi(value.c_str());
        else if (key == L"-t") tile = std::max(32, _wtoi(value.c_str()));
    }
    if (name == L"realesr-animevideov3") name += L"-x" + std::to_wstring(scale);   // 倍率ごとに別のモデル
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    std::wstring error;
    try { Run(in, out, folder + L"\\" + name, scale, tile); }
    catch (const ImageError& e) { error = e.message; }
    catch (const std::exception&) { error = L"メモリが足りません"; }
    if (error.empty()) return 0;
    char text[1024] = {};
    WideCharToMultiByte(CP_UTF8, 0, error.c_str(), -1, text, sizeof(text) - 1, nullptr, nullptr);
    fprintf(stderr, "%s\n", text);
    return 1;
}
