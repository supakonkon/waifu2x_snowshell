#include "Upscale.h"
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {
struct Handle {
    HANDLE h = nullptr;
    ~Handle() { close(); }
    void close() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = nullptr; }
};

[[noreturn]] void Fail(const std::wstring& what) { throw ImageError{what + L"：" + WindowsError(GetLastError())}; }

struct WorkFolder {
    std::wstring path;
    WorkFolder() {
        wchar_t temp[MAX_PATH + 1];
        if (!GetTempPathW(MAX_PATH + 1, temp)) Fail(L"作業フォルダーを作れません");
        static std::atomic<unsigned> serial{0};
        path = std::wstring(temp) + L"snowshell-lite-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial);
        if (!CreateDirectoryW(path.c_str(), nullptr)) Fail(L"作業フォルダーを作れません");
    }
    ~WorkFolder() {
        WIN32_FIND_DATAW d;
        HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &d);
        if (find != INVALID_HANDLE_VALUE) {
            do if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((path + L"\\" + d.cFileName).c_str());
            while (FindNextFileW(find, &d));
            FindClose(find);
        }
        RemoveDirectoryW(path.c_str());
    }
};

struct TemporaryFile {
    std::wstring path;
    ~TemporaryFile() { if (!path.empty()) DeleteFileW(path.c_str()); }
};

// エンジンは異常でも終了コード0を返すことがあるため、エラー出力も見る（snowshell由来）。
bool IsVulkanError(const std::string& line) {
    for (const char* p : {"vkQueueSubmit failed ", "vkWaitForFences failed ", "vkAllocateMemory failed "})
        if (line.compare(0, strlen(p), p) == 0) return true;
    return false;
}

// エンジンのログに出るGPUの一覧。例: [0 NVIDIA GeForce GTX 1050 Ti]  queueC=...
std::vector<Gpu> ParseGpus(const std::string& log) {
    std::vector<Gpu> found;
    for (size_t at = 0, end; at < log.size(); at = end + 1) {
        end = log.find('\n', at);
        const std::string line = log.substr(at, end - at);
        const size_t space = line.find(' '), close = line.find("]  queueC=");
        if (line[0] != '[' || close == std::string::npos || space > close) continue;
        Gpu gpu;
        gpu.id = FromUtf8(line.substr(1, space - 1));
        gpu.name = FromUtf8(line.substr(space + 1, close - space - 1));
        if (std::none_of(found.begin(), found.end(), [&](const Gpu& g) { return g.id == gpu.id; })) found.push_back(gpu);
    }
    return found;
}

// Vulkanから見えるGPUの名前と種類。Vulkanがない、使えるGPUがないときは空。
std::vector<Gpu> QueryVulkan() {
    // vulkan.hのうち使う部分だけ
    struct InstanceInfo { int type; const void* next; unsigned flags; const void* application; unsigned layers; const char* const* layerNames; unsigned extensions; const char* const* extensionNames; };
    struct Properties { unsigned api, driver, vendor, device; int type; char name[256]; BYTE rest[4096]; };   // 後半は使わないので余裕を持って取る
    using Vk = void*;
    std::vector<Gpu> found;
    HMODULE dll = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return found;
    const auto create = (int (WINAPI*)(const InstanceInfo*, const void*, Vk*))(void*)GetProcAddress(dll, "vkCreateInstance");
    const auto destroy = (void (WINAPI*)(Vk, const void*))(void*)GetProcAddress(dll, "vkDestroyInstance");
    const auto enumerate = (int (WINAPI*)(Vk, unsigned*, Vk*))(void*)GetProcAddress(dll, "vkEnumeratePhysicalDevices");
    const auto describe = (void (WINAPI*)(Vk, Properties*))(void*)GetProcAddress(dll, "vkGetPhysicalDeviceProperties");
    InstanceInfo info = {};
    info.type = 1;   // VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO
    Vk instance = nullptr, devices[16];
    unsigned count = 16;
    if (create && destroy && enumerate && describe && create(&info, nullptr, &instance) == 0) {
        if (enumerate(instance, &count, devices) >= 0)
            for (unsigned i = 0; i < count; ++i) {
                auto p = std::make_unique<Properties>();
                describe(devices[i], p.get());
                Gpu gpu;
                gpu.name = FromUtf8(p->name);
                // Direct3D経由の互換ドライバーは、同じGPUの本来のドライバーより後に回す
                const bool indirect = gpu.name.compare(0, 20, L"Microsoft Direct3D12") == 0;
                gpu.kind = p->type == 4 ? GpuKind::Software : indirect ? GpuKind::Other : p->type == 2 ? GpuKind::Discrete : p->type == 1 ? GpuKind::Integrated : GpuKind::Other;
                found.push_back(gpu);
            }
        destroy(instance, nullptr);
    }
    FreeLibrary(dll);
    return found;
}

void RunEngine(const std::wstring& exe, const std::wstring& arguments, const std::atomic<bool>& cancel,
    const std::function<void(const std::wstring&)>& percent, std::string* log = nullptr) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);   // vulkan-1.dllがない、エンジンが落ちたなどでWindowsのダイアログを出さない
    const std::wstring folder = exe.substr(0, exe.find_last_of(L'\\'));
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    Handle read, write, nul, process, job;
    if (!CreatePipe(&read.h, &write.h, &inherit, 0) || !SetHandleInformation(read.h, HANDLE_FLAG_INHERIT, 0)) Fail(L"エンジンを準備できません");
    nul.h = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    // 本体が落ちてもエンジンを残さない。
    job.h = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job.h) SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limit, sizeof(limit));

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nul.h;
    startup.hStdOutput = startup.hStdError = write.h;
    PROCESS_INFORMATION info = {};
    std::wstring command = L"\"" + exe + L"\" " + arguments;
    if (!CreateProcessW(exe.c_str(), &command[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, folder.c_str(), &startup, &info))
        Fail(L"エンジンを起動できません");
    process.h = info.hProcess;
    if (job.h) AssignProcessToJobObject(job.h, process.h);
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    write.close();

    std::string line, lastLine, vulkanError;
    auto endLine = [&] {
        if (line.empty()) return;
        if (log) *log += line + "\n";
        if (IsVulkanError(line)) { if (vulkanError.empty()) vulkanError = line; }
        if (line.back() == '%') percent(std::to_wstring(atoi(line.c_str())) + L"%");
        else lastLine = line;
        line.clear();
    };
    auto drain = [&] {
        DWORD available = 0, n = 0;
        char buffer[4096];
        while (PeekNamedPipe(read.h, nullptr, 0, nullptr, &available, nullptr) && available &&
               ReadFile(read.h, buffer, std::min<DWORD>(available, sizeof(buffer)), &n, nullptr) && n)
            for (DWORD i = 0; i < n; ++i) {
                if (buffer[i] == '\r' || buffer[i] == '\n') endLine();
                else if (line.size() < 1024) line += buffer[i];
            }
    };
    while (WaitForSingleObject(process.h, 50) == WAIT_TIMEOUT) {
        drain();
        if (cancel) {
            TerminateProcess(process.h, 1);
            WaitForSingleObject(process.h, INFINITE);
            throw Cancelled{};
        }
    }
    drain();
    endLine();
    DWORD code = 1;
    GetExitCodeProcess(process.h, &code);
    if (!vulkanError.empty()) throw ImageError{L"GPU処理に失敗：" + FromUtf8(vulkanError)};
    if (code) throw ImageError{L"エンジンが異常終了（" + std::to_wstring((int)code) + L"）：" + FromUtf8(lastLine)};
}

// 保存する場所。フォルダーごと入れた画像は「<名前>_upscaled」（透過は「<名前>_cutout」）に、中の構造を保って置く。
std::wstring OutputFolder(const Job& job, const std::wstring& place, bool cutout) {
    const std::wstring own = job.input.substr(0, job.input.find_last_of(L'\\'));
    if (job.folder.empty()) return place.empty() ? own : place;
    return (place.empty() ? job.folder : place + job.folder.substr(job.folder.find_last_of(L'\\'))) + (cutout ? L"_cutout" : L"_upscaled") + own.substr(job.folder.size());
}

void MakeFolders(const std::wstring& path) {
    // ドライブの直下を作ろうとすると、Windowsでは「既にある」ではなく「アクセス拒否」になることがあるので、先に調べる
    const DWORD attributes = GetFileAttributesW((path + L"\\").c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && attributes & FILE_ATTRIBUTE_DIRECTORY) return;
    if (CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) return;
    const size_t slash = path.find_last_of(L'\\');
    if (GetLastError() != ERROR_PATH_NOT_FOUND || slash == std::wstring::npos) Fail(L"出力フォルダーを作れません");
    MakeFolders(path.substr(0, slash));
    if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) Fail(L"出力フォルダーを作れません");
}

// 同名があれば番号を足す。上書きなしの移動そのものを衝突判定に使う（snowshell由来）。
std::wstring Publish(const std::wstring& temporary, const std::wstring& stem, const std::wstring& extension) {
    for (unsigned n = 0; ; ++n) {
        const std::wstring path = stem + (n ? L"_" + std::to_wstring(n) : L"") + extension;
        if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) return path;
        const DWORD e = GetLastError();
        if (e != ERROR_FILE_EXISTS && e != ERROR_ALREADY_EXISTS) Fail(L"保存できません");
    }
}

const std::vector<int> Tiles = {0, 128, 64};   // GPUの分割。0はエンジン任せ

// 1回分の拡大。gpuは"-1"ならCPU。出力まで調べ、駄目ならImageErrorを投げる。
void RunPass(const Algorithm& a, const Pass& pass, const std::wstring& gpu, int tile, bool tta, const std::wstring& in, const std::wstring& out, Size size,
    const std::atomic<bool>& cancel, const std::function<void(const std::wstring&)>& percent) {
    const bool cpu = gpu == L"-1";
    // 公式エンジンのCPU処理は、透明ありの画像を2枚以上に分割すると落ちる。色だけを渡し、透明度は別に拡大して戻す。
    const bool separate = cpu && !a.esrgan() && HasAlpha(in);
    const std::wstring source = separate ? out + L".color.png" : in;
    Size read;   // 読んだ画像の大きさ
    if (separate) {
        const auto pixels = ReadPixels(in, read);
        WritePixels(source, read, pixels, false);
    }
    std::wstring arguments = L"-i \"" + source + L"\" -o \"" + out + L"\" -s " + std::to_wstring(pass.scale);
    // モデルの場所は実行ファイルのフォルダーから見た位置
    const std::wstring models = cpu ? L"..\\engines\\" + std::wstring(a.engine) + L"\\" : L"";
    if (a.esrgan()) arguments += L" -m " + models + L"models -n " + a.model;
    else arguments += L" -m " + models + a.model + L" -n " + std::to_wstring(pass.noise);
    if (tile) arguments += L" -t " + std::to_wstring(tile);
    // GPU番号は必ず渡す。省くとReal-CUGANは、GPUがないとき何も言わずにCPUで動く。
    if (!cpu || !a.esrgan()) arguments += L" -g " + gpu;
    if (cpu && !a.esrgan()) arguments += L" -j 1:" + std::to_wstring(std::max(1u, std::thread::hardware_concurrency())) + L":1";
    if (!cpu && tta) arguments += L" -x";
    DeleteFileW(out.c_str());
    RunEngine(EnginePath(a, cpu), arguments, cancel, percent);
    if (!(ReadSize(out) == size)) throw ImageError{L"エンジンの出力サイズが不正です"};
    if (separate) {
        const std::wstring scaled = out + L".alpha.png";
        SaveFinal(in, scaled, size, Format::Png, in);
        auto pixels = ReadPixels(out, read);
        const auto mask = ReadPixels(scaled, read);
        for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = mask[i];
        WritePixels(out, size, pixels, true);
    }
    if (IsBlack(out, 2) && !IsBlack(in, 16)) throw ImageError{L"エンジンが真っ黒な画像を返しました"};
}

bool GpuListed(const Algorithm& a, const Gpu& gpu, const std::atomic<bool>& cancel) {
    const auto now = ListGpus(a, cancel);
    return std::any_of(now.begin(), now.end(), [&](const Gpu& g) { return g.id == gpu.id && g.name == gpu.name; });
}

// 小さな見本を同じモデルで処理できるか
bool GpuWorks(const Algorithm& a, const Pass& pass, const Gpu& gpu, const std::wstring& folder, const std::atomic<bool>& cancel) {
    const Size size = {64, 64};
    std::vector<BYTE> pixels((size_t)size.w * size.h * 4, 255);
    for (size_t i = 0; i < pixels.size(); i += 4) pixels[i] = (BYTE)(i / 4 % size.w * 4), pixels[i + 1] = (BYTE)(i / 4 / size.w * 4);
    const std::wstring in = folder + L"\\sample.png", out = folder + L"\\sample-out.png";
    WritePixels(in, size, pixels, false);
    try { RunPass(a, pass, gpu.id, Tiles.back(), false, in, out, {size.w * pass.scale, size.h * pass.scale}, cancel, [](const std::wstring&) {}); }
    catch (const ImageError&) { return false; }
    return true;
}

// switchedは途中でCPUに切り替えた理由で、「何が起きたか：エラーの詳細」の形。最小の画面でも切れないよう、詳細は2行目に回す。
void ReportDevice(const Batch& batch, const std::wstring& switched = L"") {
    if (!batch.device) return;
    const size_t colon = switched.find(L'：');
    if (!switched.empty()) batch.device(switched.substr(0, colon) + L"（とても遅い）\n" + switched.substr(colon + 1), true);
    else if (!batch.gpu.id.empty()) batch.device(batch.gpu.name, false);
    else if (batch.reason.empty()) batch.device(L"CPU", false);
    else batch.device(L"CPU（とても遅い）。" + batch.reason, true);
}

std::wstring Number(double v) {
    wchar_t s[32];
    swprintf(s, 32, L"%g", v);
    return s;
}
}

std::wstring AppFolder() {
    std::vector<wchar_t> path(32768);
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
    const std::wstring s(path.data(), n);
    return s.substr(0, s.find_last_of(L'\\'));
}

// CPU処理はcpu\の実行ファイルを使う。隣に「GPUは0個」と答えるvulkan-1.dllがあり、本物のVulkanを使わない。
std::wstring EnginePath(const Algorithm& a, bool cpu) {
    return AppFolder() + (cpu ? L"\\cpu\\" : L"\\engines\\" + std::wstring(a.engine) + L"\\") + (cpu && a.esrgan() ? L"realesrgan-cpu.exe" : a.exe);
}

std::wstring CutoutPath() { return AppFolder() + L"\\engines\\cutout-ggml\\vision-cli.exe"; }
std::wstring ModelPath(const Cutter& c) { return AppFolder() + L"\\engines\\cutout-models\\" + c.model; }

void CheckWritable(const std::wstring& folder) {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS);   // 空のドライブで、Windowsのダイアログを出さない
    const std::wstring path = folder + L"\\~snowshell-check-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    Handle file;
    DWORD n;
    file.h = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file.h == INVALID_HANDLE_VALUE || !WriteFile(file.h, "", 1, &n, nullptr)) Fail(folder + L"\\ に書き込めません");   // 1バイト書いて、満杯も見つける
}

std::vector<Gpu> ListGpus() {
    const std::atomic<bool> never{false};
    return ListGpus(Algorithms()[0], never);
}

std::vector<Gpu> ListGpus(const Algorithm& a, const std::atomic<bool>& cancel) {
    std::vector<Gpu> found;
    const auto known = QueryVulkan();
    if (known.empty()) return found;   // GPUがないと、waifu2xのエンジンは一覧も出さずに落ちる
    try {
        WorkFolder empty;   // 空のフォルダーを渡すと、GPUの一覧だけ出して終わる
        std::string log;
        try { RunEngine(EnginePath(a, false), L"-i \"" + empty.path + L"\" -o \"" + empty.path + L"\"", cancel, [](const std::wstring&) {}, &log); }
        catch (const ImageError&) {}   // 一覧が出ていれば終了コードは問わない
        found = ParseGpus(log);
        // 番号はエンジンのもの、種類はVulkanに聞いたものを、名前で突き合わせる
        for (Gpu& g : found) for (const Gpu& k : known) if (g.name == k.name) g.kind = k.kind;
    } catch (const ImageError&) {}
    return found;
}

const Gpu* PickGpu(const std::vector<Gpu>& gpus) {
    const auto best = std::min_element(gpus.begin(), gpus.end(), [](const Gpu& a, const Gpu& b) { return a.kind < b.kind; });
    return best == gpus.end() || best->kind == GpuKind::Software ? nullptr : &*best;
}

namespace {
void CheckLimits(Size out, Format format) {
    if (format == Format::Webp && std::max(out.w, out.h) > WebpMaxEdge) throw ImageError{L"WebPは1辺16383pxまでです。PNGを選んでください"};
    if ((format == Format::Avif || format == Format::Smaller) && (std::max(out.w, out.h) > AvifMaxEdge || (unsigned long long)out.w * out.h > AvifMaxPixels)) throw ImageError{L"AVIFは1辺32768px、約2億6800万画素までです。PNGを選んでください"};
}

// 使うGPUを、一括処理の初めに一度だけ決める
void ChooseGpu(const Algorithm& a, const Settings& s, const std::atomic<bool>& cancel, Batch& batch) {
    if (!s.cpu) {
        const auto gpus = ListGpus(a, cancel);
        if (const Gpu* gpu = PickGpu(gpus)) batch.gpu = *gpu;
        else batch.reason = L"使えるGPUが見つかりません";
    }
    batch.chosen = true;
    ReportDevice(batch);
}

// 背景の透過。GPUで失敗したらCPUでやり直す。分割はできないので、拡大と違って途中の段階はない。
Upscaled Cut(const Job& job, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(const std::wstring&)>& status) {
    const Cutter& c = Cutters().at(s.cutter);
    CheckLimits(ReadSize(job.input), s.format);
    Upscaled done;
    const auto folder = std::make_shared<WorkFolder>();
    done.folder = folder;
    done.name = folder->path.substr(folder->path.find_last_of(L'\\') + 1);
    done.alpha = s.finish != Finish::Fill;
    status(L"準備中");
    Result& result = done.result;
    const std::wstring in = folder->path + L"\\0.png", mask = folder->path + L"\\mask.png";
    done.png = folder->path + L"\\1.png";
    Normalize(job.input, in);
    if (s.cutOnNas && !batch.cutNas.off) {
        if (batch.device && !batch.cutNas.told) batch.device(L"NAS", false);
        status(L"NAS 透過中");
        try {
            const Masked masked = NasMask(batch.cutNas, in, mask, ReadSize(in), c.model, cancel);
            status(L"切り抜き中");
            CutOut(in, mask, done.png, s.finish, s.color);
            result.cpu = masked.cpu;
            result.note = masked.note;
            result.device = masked.cpu ? L"NASのCPU" : L"NASのGPU";
            if (batch.device) batch.device(masked.cpu ? L"NASのCPU（遅い）。NASのGPUを使えません\n" + masked.note : result.device, masked.cpu);
            batch.cutNas.told = true;
            return done;
        } catch (const NasUnavailable& e) {
            batch.cutNas.off = e.rest;
            batch.cutNas.detail = e.detail;
            if (batch.cutNas.switched) batch.cutNas.switched(e);
        }
    }
    if (!batch.chosen) ChooseGpu(Algorithms()[0], s, cancel, batch);
    else if (s.cutOnNas) ReportDevice(batch);
    result.cpu = batch.gpu.id.empty() || batch.heavy;
    if (result.cpu) result.note = batch.reason;
    for (std::wstring gpuError;;) {
        status(result.cpu ? L"CPU 透過中" : L"透過中");
        try {
            DeleteFileW(mask.c_str());
            RunEngine(CutoutPath(), L"birefnet -i \"" + in + L"\" -o \"" + mask + L"\" -m \"" + ModelPath(c) + L"\" -b " + (result.cpu ? L"cpu" : L"gpu"), cancel, [](const std::wstring&) {});
            ReadSize(mask);   // 書けていなければここで失敗する
            break;
        } catch (const ImageError& e) {
            if (result.cpu) throw ImageError{gpuError.empty() ? e.message : L"GPU（" + gpuError + L"）、CPU（" + e.message + L"）とも失敗"};
            gpuError = e.message;
        }
        // どの画像も同じ大きさに直して処理するので、1枚が載らなければ残りも載らない
        result.cpu = batch.heavy = true;
        result.note = batch.reason = L"このモデルをGPUで動かせないため、CPUで処理：" + gpuError;
        ReportDevice(batch, result.note);
    }
    if (cancel) throw Cancelled{};
    status(L"切り抜き中");
    CutOut(in, mask, done.png, s.finish, s.color);
    result.device = result.cpu ? L"CPU" : batch.gpu.name;
    if (s.cutOnNas) result.note += (result.note.empty() ? L"" : L"\n") + batch.cutNas.detail;
    return done;
}

Upscaled Scale(const Job& job, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(const std::wstring&)>& status) {
    const Algorithm& a = Algorithms().at(s.algorithm);
    const Size in = ReadSize(job.input);
    const Size out = TargetSize(in, s.target);
    if (out.w < in.w || out.h < in.h) throw ImageError{L"元画像が指定サイズより大きいため処理しません"};
    const auto passes = PlanPasses(a, s.noise, in, out);

    Size check = in;
    for (const Pass& p : passes) {
        check = {check.w * p.scale, check.h * p.scale};
        if ((unsigned long long)check.w * check.h * 4 > 0x7fffffffULL) throw ImageError{L"出力が大きすぎます。「大きさ」の値を下げてください"};
    }

    CheckLimits(out, s.format);

    Upscaled done;
    const auto folder = std::make_shared<WorkFolder>();
    const WorkFolder& work = *folder;
    done.folder = folder;
    status(L"準備中");
    if (!batch.chosen) ChooseGpu(a, s, cancel, batch);
    else if (batch.detour) ReportDevice(batch);   // GPUに戻る
    batch.detour = false;
    Result& result = done.result;
    result.cpu = batch.gpu.id.empty();
    if (result.cpu) result.note = batch.reason;
    std::wstring current = work.path + L"\\0.png";
    Normalize(job.input, current);
    const bool alpha = HasAlpha(current);
    Size size = in;
    for (size_t i = 0; i < passes.size(); ++i) {
        const std::wstring next = work.path + L"\\" + std::to_wstring(i + 1) + L".png";
        // 同梱のReal-ESRGANは透明ありの2倍でGPU処理に失敗するため、TTAで避ける（snowshell由来）。
        const bool tta = s.tta || (a.esrgan() && alpha && passes[i].scale == 2);
        const std::wstring stage = passes.size() > 1 ? L"拡大中 " + std::to_wstring(i + 1) + L"/" + std::to_wstring(passes.size()) + L" " : L"拡大中 ";
        size = {size.w * passes[i].scale, size.h * passes[i].scale};

        // GPUのメモリ不足や黒画像なら分割を細かくし、それでも駄目ならCPUに切り替える。
        std::wstring gpuError;
        for (size_t tile = batch.tileStep;; ++tile) {
            if (cancel) throw Cancelled{};
            const std::wstring label = (result.cpu ? L"CPU " : tile > batch.tileStep ? L"分割" + std::to_wstring(Tiles[tile]) + L"で再試行 " : L"") + stage;
            status(label);
            try {
                RunPass(a, passes[i], result.cpu ? L"-1" : batch.gpu.id, result.cpu ? 128 : Tiles[tile], tta, current, next, size, cancel,
                    [&](const std::wstring& p) { status(label + p); });
                if (!result.cpu) batch.tileStep = tile;
                break;
            } catch (const ImageError& e) {
                if (result.cpu) throw ImageError{gpuError.empty() ? e.message : L"GPU（" + gpuError + L"）、CPU（" + e.message + L"）とも失敗"};
                if (gpuError.empty()) gpuError = e.message;
            }
            // GPUが消えていれば再試行しない。全部失敗したら小さな見本を処理させ、GPUの故障か画像固有の失敗かを見分ける。
            const bool last = tile + 1 == Tiles.size();
            status(L"GPUを確認中");
            const bool listed = GpuListed(a, batch.gpu, cancel);
            if (listed && !last) continue;
            const bool works = listed && GpuWorks(a, passes[i], batch.gpu, work.path, cancel);
            batch.misses = works ? 0 : batch.misses + 1;
            result.cpu = true;
            // 画面表示などでVRAMが一時的に足りないこともあるので、一覧にあるうちは2枚続くまで見限らない。
            batch.detour = works || (listed && batch.misses < 2);
            if (works) result.note = L"この画像はGPUで処理できないため、CPUで処理：" + gpuError;
            else if (batch.detour) result.note = L"GPUが一時的に使えないため、この画像だけCPUで処理：" + gpuError;
            else {
                result.note = batch.reason = L"GPUが使えなくなり、残りもCPUで処理：" + gpuError;
                batch.gpu = {};
            }
            ReportDevice(batch, result.note);
        }
        DeleteFileW(current.c_str());
        current = next;
    }

    if (cancel) throw Cancelled{};
    result.device = result.cpu ? L"CPU" : batch.gpu.name;
    if (!result.cpu) batch.misses = 0;
    if (!result.cpu && batch.tileStep) result.note = L"GPUのメモリ不足などのため分割を" + std::to_wstring(Tiles[batch.tileStep]) + L"に縮小";
    if (result.cpu && s.tta) result.note += (result.note.empty() ? L"" : L"。") + std::wstring(L"CPUではTTAなし");
    done.png = current;
    done.name = work.path.substr(work.path.find_last_of(L'\\') + 1);
    done.alpha = alpha;
    return done;
}

// 縮小、変換、書き出し
Result Save(const Upscaled& image, const Job& job, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(const std::wstring&)>& status) {
    if (cancel) throw Cancelled{};
    const Size in = ReadSize(job.input), out = s.cutout ? in : TargetSize(in, s.target);
    Result result = image.result;
    const Format format = s.format == Format::Jpeg && image.alpha ? Format::Png : s.format;   // JPEGは透明を持てない
    const bool wanted = s.nas && NasCan(format);
    if (wanted) result.converter = batch.nas.off ? L"PC" : L"NAS";
    status(wanted ? L"保存中（" + result.converter + L"）" : L"保存中");
    const size_t slash = job.input.find_last_of(L'\\');
    const std::wstring folder = OutputFolder(job, s.place, s.cutout);
    std::wstring name = job.input.substr(slash + 1);
    name = name.substr(0, name.find_last_of(L'.'));
    MakeFolders(folder);
    TemporaryFile temporary{folder + L"\\~snowshell-" + image.name.substr(15) + L".tmp"};
    Saved saved;
    if (wanted && !batch.nas.off) {
        try { saved = NasSave(batch.nas, image.png, temporary.path, out, format, job.input, cancel); }
        catch (const NasUnavailable& e) {
            batch.nas.off = e.rest;
            batch.nas.detail = e.detail;
            if (batch.nas.switched) batch.nas.switched(e);
            result.converter = L"PC";
            status(L"保存中（PC）");
        }
    }
    if (result.converter == L"PC") result.converterNote = batch.nas.detail;
    if (result.converter != L"NAS") saved = SaveFinal(image.png, temporary.path, out, format, job.input, &cancel);
    if (cancel) throw Cancelled{};
    result.saved = saved.note;
    std::wstring cutTag;
    if (s.cutout) {
        cutTag = L"cut-" + std::wstring(Cutters().at(s.cutter).tag);
        wchar_t color[8];
        swprintf(color, 8, L"-%02x%02x%02x", GetRValue(s.color), GetGValue(s.color), GetBValue(s.color));
        if (s.finish != Finish::Keep) cutTag += s.finish == Finish::Hard ? L"-hard" : color;
    }
    const std::wstring label = s.target.by == ByScale ? L"x" + Number(s.target.value) : s.target.by == ByMegapixel ? Number(s.target.value) + L"mp" : (s.target.by == ByShortEdge ? L"short" : L"") + Number(s.target.value) + L"px";
    result.path = Publish(temporary.path, folder + L"\\" + name + L"_" + (s.cutout ? cutTag : Algorithms().at(s.algorithm).tag + (L"_" + label)), saved.format == Format::Jpeg ? L".jpg" : saved.format == Format::Webp ? L".webp" : saved.format == Format::Avif ? L".avif" : L".png");
    temporary.path.clear();
    return result;
}
}

Result Upscale(const Job& job, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(const std::wstring&)>& status) {
    struct CleanUp { Batch& batch; ~CleanUp() { NasCleanUp(batch.nas); NasCleanUp(batch.cutNas); } } cleanUp{batch};
    return Save(s.cutout ? Cut(job, s, cancel, batch, status) : Scale(job, s, cancel, batch, status), job, s, cancel, batch, status);
}

void UpscaleAll(const std::vector<Job>& jobs, const Settings& s, const std::atomic<bool>& cancel, Batch& batch,
    const std::function<void(size_t, State, const std::wstring&, const Result*)>& report) {
    std::mutex lock;
    std::condition_variable changed;
    std::deque<std::pair<size_t, Upscaled>> waiting;   // 保存待ち。lockで守る
    bool ended = false;
    auto attempt = [&](size_t i, const std::function<void(const std::function<void(const std::wstring&)>&)>& work) {
        try { work([&](const std::wstring& text) { report(i, State::Working, text, nullptr); }); }
        catch (const Cancelled&) { report(i, State::Stopped, L"", nullptr); }
        catch (const ImageError& e) { report(i, State::Failed, e.message, nullptr); }
        catch (const std::exception&) { report(i, State::Failed, L"メモリ不足などの内部エラー", nullptr); }
    };
    std::thread saver([&] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            std::unique_lock<std::mutex> hold(lock);
            changed.wait(hold, [&] { return ended || !waiting.empty(); });
            if (waiting.empty()) break;
            const auto next = std::move(waiting.front());
            waiting.pop_front();
            hold.unlock();
            changed.notify_all();
            attempt(next.first, [&](const auto& status) {
                const Result r = Save(next.second, jobs[next.first], s, cancel, batch, status);
                report(next.first, State::Done, L"", &r);
            });
        }
        NasCleanUp(batch.nas);
        if (SUCCEEDED(com)) CoUninitialize();
    });
    for (size_t i = 0; i < jobs.size(); ++i) {
        {   // 途中の画像で作業フォルダーがあふれないよう、2枚たまったら空くまで待つ。中止のときは、すぐ全部はける
            std::unique_lock<std::mutex> hold(lock);
            changed.wait(hold, [&] { return waiting.size() < 2; });
        }
        if (cancel) break;
        attempt(i, [&](const auto& status) {
            Upscaled done = s.cutout ? Cut(jobs[i], s, cancel, batch, status) : Scale(jobs[i], s, cancel, batch, status);
            report(i, State::Scaled, L"", nullptr);
            std::lock_guard<std::mutex> hold(lock);
            waiting.emplace_back(i, std::move(done));
        });
        changed.notify_all();
    }
    { std::lock_guard<std::mutex> hold(lock); ended = true; }
    changed.notify_all();
    saver.join();
    NasCleanUp(batch.cutNas);
}
