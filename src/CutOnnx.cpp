// 透過のうち、ONNX形式のモデル（BEN3）を動かす。画像を読み、前景ほど白いマスクをPNGで書く。
// 使い方： cutout-onnx.exe -i 入力 -o マスク -m モデル.onnx -g GPUの名前（CPUなら -1）
#include <windows.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <cstring>
#define ORT_API_MANUAL_INIT
#include "dml_provider_factory.h"   // onnxruntimeの注釈マクロがDirectML.hを壊すので、先に読む
#include "onnxruntime_cxx_api.h"
#include "Image.h"

namespace {
// BEN3の入力。推論コードはrembgに合わせる
const int Edge = 1024;
const float Mean[] = {.485f, .456f, .406f}, Deviation[] = {.229f, .224f, .225f};

std::string Utf8(const std::wstring& s) {
    std::string t(WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, &t[0], (int)t.size(), nullptr, nullptr);
    t.resize(t.size() - 1);
    return t;
}

int FindAdapter(const std::wstring& name) {
    IDXGIFactory1* factory = nullptr;
    int found = -1;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory))) return found;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; found < 0 && factory->EnumAdapters1(i, &adapter) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 d = {};
        if (SUCCEEDED(adapter->GetDesc1(&d)) && name == d.Description) found = (int)i;
        adapter->Release();
    }
    factory->Release();
    return found;
}

void Run(const std::wstring& in, const std::wstring& out, const std::wstring& model, const std::wstring& gpu) {
    HMODULE dll = LoadLibraryW(L"onnxruntime.dll");
    const auto base = dll ? (const OrtApiBase* (ORT_API_CALL*)())(void*)GetProcAddress(dll, "OrtGetApiBase") : nullptr;
    const OrtApi* api = base ? base()->GetApi(ORT_API_VERSION) : nullptr;
    if (!api) throw ImageError{L"onnxruntime.dllを使えません"};
    Ort::InitApi(api);
    Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "cutout");
    Ort::SessionOptions options;
    options.DisableMemPattern();   // DirectMLの決まり。CPUでも、メモリが約3割減って速さは変わらない
    options.DisableCpuMemArena();
    if (gpu != L"-1") {
        const int adapter = FindAdapter(gpu);
        if (adapter < 0) throw ImageError{L"DirectMLからGPUが見えません"};
        options.SetExecutionMode(ORT_SEQUENTIAL);
        const OrtDmlApi* dml = nullptr;
        Ort::ThrowOnError(api->GetExecutionProviderApi("DML", ORT_API_VERSION, (const void**)&dml));
        Ort::ThrowOnError(dml->SessionOptionsAppendExecutionProvider_DML(options, adapter));
    }
    Ort::Session session(env, model.c_str(), options);

    Size size;
    const auto pixels = ReadPixels(in, size);
    const Size inner = {Edge, Edge};
    const std::wstring small = out + L".small.png";
    // 透明な部分の色を持ち込まないよう、不透明にしてから縮める
    WritePixels(small, size, pixels, false);
    SaveFinal(small, small + L"2.png", inner, Format::Png, small);
    Size read;
    const auto shrunk = ReadPixels(small + L"2.png", read);
    DeleteFileW(small.c_str());
    DeleteFileW((small + L"2.png").c_str());
    const size_t count = (size_t)Edge * Edge;
    std::vector<float> input(3 * count);
    for (int c = 0; c < 3; ++c)
        for (size_t i = 0; i < count; ++i) input[c * count + i] = (shrunk[i * 4 + 2 - c] / 255.f - Mean[c]) / Deviation[c];

    Ort::AllocatorWithDefaultOptions allocator;
    const auto inputName = session.GetInputNameAllocated(0, allocator), outputName = session.GetOutputNameAllocated(0, allocator);
    const char* inputs[] = {inputName.get()}, *outputs[] = {outputName.get()};
    const int64_t shape[] = {1, 3, Edge, Edge};
    const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value tensor = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), shape, 4);
    const auto result = session.Run(Ort::RunOptions{nullptr}, inputs, &tensor, 1, outputs, 1);
    if (result[0].GetTensorTypeAndShapeInfo().GetElementCount() != count) throw ImageError{L"モデルの出力の大きさが合いません"};
    const float* values = result[0].GetTensorData<float>();
    std::vector<BYTE> mask(count * 4, 255);
    for (size_t i = 0; i < count; ++i) {
        if (!(values[i] > -1 && values[i] < 2)) throw ImageError{L"モデルの出力が壊れています"};
        mask[i * 4] = mask[i * 4 + 1] = mask[i * 4 + 2] = (BYTE)(std::min(1.f, std::max(0.f, values[i])) * 255 + .5f);
    }
    WritePixels(out, inner, mask, false);
}
}

int wmain(int argc, wchar_t** argv) {
    std::wstring in, out, model, gpu = L"-1";
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring key = argv[i], value = argv[i + 1];
        if (key == L"-i") in = value;
        else if (key == L"-o") out = value;
        else if (key == L"-m") model = value;
        else if (key == L"-g") gpu = value;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    std::string error;
    try { Run(in, out, model, gpu); }
    catch (const ImageError& e) { error = Utf8(e.message); }
    catch (const Ort::Exception& e) { error = e.what(); }
    catch (const std::exception&) { error = Utf8(L"メモリが足りません"); }
    for (char& c : error) if (c == '\n' || c == '\r') c = ' ';
    if (!error.empty()) fprintf(stderr, "%s\n", error.c_str());
    fflush(stderr);
    // DirectMLは後始末で落ちることがある。マスクは書き終えているので、そのまま終わる
    TerminateProcess(GetCurrentProcess(), error.empty() ? 0 : 1);
}
