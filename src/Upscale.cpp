#include "Upscale.h"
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

std::wstring FromUtf8(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

void RunEngine(const Algorithm& a, const std::wstring& arguments, const std::atomic<bool>& cancel,
    const std::function<void(const std::wstring&)>& percent) {
    const std::wstring exe = EnginePath(a);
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
        if (IsVulkanError(line)) { if (vulkanError.empty()) vulkanError = line; }
        if (line.back() == '%') percent(FromUtf8(line));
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

void MakeFolders(const std::wstring& path) {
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

std::wstring EnginePath(const Algorithm& a) { return AppFolder() + L"\\engines\\" + a.engine + L"\\" + a.exe; }

std::wstring Upscale(const Job& job, const Settings& s, const std::atomic<bool>& cancel,
    const std::function<void(const std::wstring&)>& status) {
    const Algorithm& a = Algorithms().at(s.algorithm);
    const Size in = ReadSize(job.input);
    const Size out = TargetSize(in, s.target);
    if (out.w < in.w || out.h < in.h) throw ImageError{L"元画像が指定サイズより大きいため処理しません"};
    const auto passes = PlanPasses(a, s.noise, in, out);

    Size check = in;
    for (const Pass& p : passes) {
        check = {check.w * p.scale, check.h * p.scale};
        if ((unsigned long long)check.w * check.h * 4 > 0x7fffffffULL) throw ImageError{L"出力が大きすぎます。倍率か長辺を下げてください"};
    }

    WorkFolder work;
    status(L"準備中");
    std::wstring current = work.path + L"\\0.png";
    Normalize(job.input, current);
    Size size = in;
    for (size_t i = 0; i < passes.size(); ++i) {
        const std::wstring next = work.path + L"\\" + std::to_wstring(i + 1) + L".png";
        const std::wstring arguments = L"-i \"" + current + L"\" -o \"" + next + L"\" -m " + a.model +
            L" -s " + std::to_wstring(passes[i].scale) + L" -n " + std::to_wstring(passes[i].noise) + (s.tta ? L" -x" : L"");
        const std::wstring stage = passes.size() > 1 ? L"拡大中 " + std::to_wstring(i + 1) + L"/" + std::to_wstring(passes.size()) + L" " : L"拡大中 ";
        size = {size.w * passes[i].scale, size.h * passes[i].scale};
        auto verify = [&] {
            if (!(ReadSize(next) == size)) throw ImageError{L"エンジンの出力サイズが不正です"};
            return !(IsBlack(next, 2) && !IsBlack(current, 16));
        };
        if (cancel) throw Cancelled{};
        status(stage);
        RunEngine(a, arguments, cancel, [&](const std::wstring& p) { status(stage + p); });
        if (!verify()) {   // Real-CUGAN等がGPUで真っ黒な画像を返す場合の救済（XyLe版の発想）
            status(L"黒画像を検出。CPUで再試行中");
            DeleteFileW(next.c_str());
            RunEngine(a, arguments + L" -t 128 -g -1", cancel, [&](const std::wstring& p) { status(L"CPUで再試行中 " + p); });
            if (!verify()) throw ImageError{L"エンジンが真っ黒な画像を返しました"};
        }
        DeleteFileW(current.c_str());
        current = next;
    }

    if (cancel) throw Cancelled{};
    status(L"保存中");
    const size_t slash = job.input.find_last_of(L'\\');
    const std::wstring folder = job.outputFolder.empty() ? job.input.substr(0, slash) : job.outputFolder;
    std::wstring name = job.input.substr(slash + 1);
    name = name.substr(0, name.find_last_of(L'.'));
    MakeFolders(folder);
    const bool jpeg = s.jpeg && !HasAlpha(current);   // JPEGは透明を持てないのでPNGにする
    TemporaryFile temporary{folder + L"\\~snowshell-" + work.path.substr(work.path.find_last_of(L'\\') + 16) + L".tmp"};
    SaveFinal(current, temporary.path, out, jpeg, job.input);
    if (cancel) throw Cancelled{};
    const std::wstring label = s.target.longEdge ? Number(s.target.value) + L"px" : L"x" + Number(s.target.value);
    const std::wstring saved = Publish(temporary.path, folder + L"\\" + name + L"_" + a.tag + L"_" + label, jpeg ? L".jpg" : L".png");
    temporary.path.clear();
    return saved;
}
