#include "Nas.h"
#include <objbase.h>
#include <map>

namespace {
const std::wstring Drive = L"A:\\", Inbox = Drive + L"temp\\snowshell";
const char* const SaveProtocol = "snowshell-save-v1", * const CutoutProtocol = "snowshell-cutout-v1", * const AuditProtocol = "snowshell-audio-audit-v1";
const unsigned long long MaxAudio = 2ull << 30, SpareRoom = 256ull << 20;   // 渡せる音源の大きさと、RAMディスクに残す空き
const unsigned MaxPixels = 80 * 1024 * 1024;
const wchar_t* Rest = L"残りの画像もNASに頼みません。次に開始したときに、また試します。";

struct File {
    HANDLE h;
    // ワーカーが改名や削除をするのを妨げないよう、共有をすべて許して開く
    File(const std::wstring& path, DWORD access, DWORD how) : h(CreateFileW(path.c_str(), access, access == GENERIC_READ ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : 0, nullptr, how, 0, nullptr)) {}
    ~File() { close(); }
    void close() { if (ok()) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
};

bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

NasUnavailable Gone() { return {L"A:\\ が使えないため、", Drive + L" が見つかりません。" + Rest, true}; }
NasUnavailable Failed(const std::wstring& why) { return {L"NASで変換できなかった画像は、", why, false}; }

// 書きかけを相手に読ませないよう、別名で書いてから改名する
bool Place(const std::wstring& folder, const std::wstring& name, const std::string& data) {
    const std::wstring part = folder + L"\\~" + name;
    {
        File file(part, GENERIC_WRITE, CREATE_ALWAYS);
        DWORD n = 0;
        if (!file.ok() || !WriteFile(file.h, data.data(), (DWORD)data.size(), &n, nullptr) || n != data.size()) return false;
    }
    return MoveFileExW(part.c_str(), (folder + L"\\" + name).c_str(), MOVEFILE_REPLACE_EXISTING);
}

// 入れ子のないJSONを読む。文字列以外の値は書かれたまま返す。形が違えば空。
std::map<std::wstring, std::wstring> Parse(const std::wstring& s) {
    std::map<std::wstring, std::wstring> found;
    size_t i = 0;
    auto skip = [&] { while (i < s.size() && wcschr(L" \t\r\n", s[i]) && s[i]) ++i; };
    auto take = [&](wchar_t c) { skip(); return i < s.size() && s[i] == c && ++i; };
    auto string = [&](std::wstring& out) {
        if (!take(L'"')) return false;
        for (; i < s.size() && s[i] != L'"'; ++i) {
            if (s[i] != L'\\') { out += s[i]; continue; }
            if (++i >= s.size()) return false;
            const wchar_t c = s[i];
            if (c != L'u') { out += c == L'n' || c == L'r' || c == L't' || c == L'b' || c == L'f' ? L' ' : c; continue; }   // 1行で出すので、改行なども空白にする
            if (i + 4 >= s.size()) return false;
            out += (wchar_t)wcstoul(s.substr(i + 1, 4).c_str(), nullptr, 16);
            i += 4;
        }
        return i < s.size() && ++i;
    };
    if (!take(L'{')) return {};
    if (take(L'}')) return found;
    do {
        std::wstring key, value;
        if (!string(key) || !take(L':')) return {};
        skip();
        if (i < s.size() && s[i] == L'"') { if (!string(value)) return {}; }
        else while (i < s.size() && (iswalnum(s[i]) || wcschr(L"+-.", s[i])) && s[i]) value += s[i++];
        if (value.empty() && s[i - 1] != L'"') return {};
        found[key] = value;
    } while (take(L','));
    return take(L'}') ? found : std::map<std::wstring, std::wstring>{};
}

using Status = std::map<std::wstring, std::wstring>;

Status ReadStatus(const std::wstring& folder) {
    std::string text(65536, 0);
    DWORD n = 0;
    File file(folder + L"\\status.json", GENERIC_READ, OPEN_EXISTING);
    if (!file.ok() || !ReadFile(file.h, &text[0], (DWORD)text.size(), &n, nullptr)) return {};
    text.resize(n);
    auto status = Parse(FromUtf8(text));
    if (status[L"id"] != folder.substr(folder.find_last_of(L'\\') + 1)) return {};
    return status;
}

// 依頼のフォルダーを消す。ワーカーが新しい依頼と思わないよう、request.jsonを最初に、cancelを最後に消す。
bool Delete(const std::wstring& folder) {
    DeleteFileW((folder + L"\\request.json").c_str());
    WIN32_FIND_DATAW d;
    HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &d);
    if (find != INVALID_HANDLE_VALUE) {
        do if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcscmp(d.cFileName, L"cancel")) DeleteFileW((folder + L"\\" + d.cFileName).c_str());
        while (FindNextFileW(find, &d));
        FindClose(find);
    }
    DeleteFileW((folder + L"\\cancel").c_str());
    if (RemoveDirectoryW(folder.c_str()) || !Exists(folder)) return true;
    Place(folder, L"cancel", "");   // 同時にワーカーが書いたものが残った。ワーカーに任せる
    return false;
}

// 1件の依頼。受け取り終えずに抜けたら取り消す。
struct Request {
    Nas& nas;
    std::wstring folder;
    bool answered = false, received = false;
    ~Request() {
        if (!received) Place(folder, L"cancel", "");
        // 返事のないワーカーは消してくれないので、自分で消す
        if ((answered && !received) || !Delete(folder)) nas.left.push_back(folder);
    }
};

std::wstring NewId() {
    GUID g;
    if (FAILED(CoCreateGuid(&g))) throw Failed(L"依頼の番号を作れません");
    wchar_t s[33];
    for (int i = 0; i < 16; ++i) swprintf(s + i * 2, 3, L"%02x", ((const BYTE*)&g)[i]);
    return s;
}

// PNGを、画素と色プロファイルだけにして写す。WICが付ける色の情報（gAMAなど）は、ワーカーが使うソフトの解釈が分かれるので渡さない。
bool Send(const std::wstring& from, const std::wstring& to, const std::vector<BYTE>& icc, const std::atomic<bool>& cancel) {
    File in(from, GENERIC_READ, OPEN_EXISTING), out(to, GENERIC_WRITE, CREATE_ALWAYS);
    auto read = [&](void* p, DWORD size) { DWORD n = 0; return ReadFile(in.h, p, size, &n, nullptr) && n == size; };
    auto write = [&](const void* p, DWORD size) { DWORD n = 0; return WriteFile(out.h, p, size, &n, nullptr) && n == size; };
    auto big = [](unsigned v) { return std::vector<BYTE>{(BYTE)(v >> 24), (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v}; };
    BYTE start[8];
    if (!in.ok() || !out.ok() || !read(start, 8) || !write(start, 8)) return false;
    for (;;) {
        if (cancel) return false;
        BYTE head[8];   // 長さと種類
        if (!read(head, 8)) return false;
        std::vector<BYTE> body((size_t)(head[0] << 24 | head[1] << 16 | head[2] << 8 | head[3]) + 4);   // CRCまで
        if (!read(body.data(), (DWORD)body.size())) return false;
        const std::string type((const char*)head + 4, 4);
        if ((type == "IHDR" || type == "IDAT" || type == "IEND") && (!write(head, 8) || !write(body.data(), (DWORD)body.size()))) return false;
        if (type == "IEND") return true;
        if (type != "IHDR" || icc.empty()) continue;
        std::vector<BYTE> chunk = {'i', 'C', 'C', 'P', 'I', 'C', 'C', 0, 0, 0x78, 0x01};   // 名前、zlib形式。中身は圧縮しない
        unsigned a = 1, b = 0, crc = ~0u;
        for (size_t i = 0; i < icc.size(); i += 65535) {
            const unsigned n = (unsigned)std::min<size_t>(65535, icc.size() - i);
            for (unsigned v : {(unsigned)(i + n == icc.size()), n, n >> 8, ~n, ~n >> 8}) chunk.push_back((BYTE)v);
            chunk.insert(chunk.end(), icc.begin() + i, icc.begin() + i + n);
        }
        for (BYTE c : icc) a = (a + c) % 65521, b = (b + a) % 65521;
        for (BYTE c : big(b << 16 | a)) chunk.push_back(c);
        for (BYTE c : chunk) { crc ^= c; for (int k = 0; k < 8; ++k) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0); }
        if (!write(big((unsigned)chunk.size() - 4).data(), 4) || !write(chunk.data(), (DWORD)chunk.size()) || !write(big(~crc).data(), 4)) return false;
    }
}

// できた画像を保存先へ写す。更新日時が今になるよう、中身だけを写す。
void Receive(const std::wstring& from, const std::wstring& to, unsigned long long size, const std::atomic<bool>& cancel) {
    auto lost = [] { const DWORD e = GetLastError(); return Exists(Drive) ? Failed(L"NASが作った画像を受け取れません：" + WindowsError(e)) : Gone(); };
    File in(from, GENERIC_READ, OPEN_EXISTING);
    if (!in.ok()) throw lost();
    File out(to, GENERIC_WRITE, CREATE_ALWAYS);
    if (!out.ok()) throw ImageError{L"保存先に書き込めません：" + WindowsError(GetLastError())};
    std::vector<BYTE> buffer(1 << 20);
    unsigned long long total = 0;
    for (DWORD n = 0, written = 0;; total += n) {
        if (cancel) throw Cancelled{};
        if (!ReadFile(in.h, buffer.data(), (DWORD)buffer.size(), &n, nullptr)) throw lost();
        if (!n) break;
        if (!WriteFile(out.h, buffer.data(), n, &written, nullptr) || written != n) throw ImageError{L"保存先に書き込めません：" + WindowsError(GetLastError())};
    }
    if (total != size) throw Failed(L"NASが作った画像の大きさが、知らせと違います");
}
}

namespace {
void CheckSize(Size size) {
    if ((unsigned long long)size.w * size.h <= MaxPixels) return;
    wchar_t mp[32];
    swprintf(mp, 32, L"%.2f", (double)size.w * size.h / 1048576);
    throw NasUnavailable{L"80MPを超える画像は、", std::wstring(L"この画像は") + mp + L"MPです。NASで変換できるのは80MPまでです。", false};
}

std::wstring NewFolder() {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS);   // A:が空のドライブでも、Windowsのダイアログを出さない
    if (!Exists(Drive)) throw Gone();
    return Inbox + L"\\" + NewId();
}

// 依頼のフォルダーを作る
void Open(const Request& request) {
    CreateDirectoryW((Drive + L"temp").c_str(), nullptr);
    CreateDirectoryW(Inbox.c_str(), nullptr);
    if (CreateDirectoryW(request.folder.c_str(), nullptr)) return;
    const DWORD e = GetLastError();
    throw NasUnavailable{L"A:\\ が使えないため、", Drive + L" に書き込めません：" + WindowsError(e) + L"\n" + Rest, true};
}

// 渡すものを置き終えたあとに依頼を出し、できあがるまで待つ。fieldsは、依頼に足すJSONの項目。whatは渡すものの呼び名。
Status Ask(Request& request, const std::string& protocol, const std::string& fields, const std::wstring& what, const std::atomic<bool>& cancel) {
    const Nas& nas = request.nas;
    const std::wstring id = request.folder.substr(request.folder.find_last_of(L'\\') + 1);
    if (!Place(request.folder, L"request.json", "{\"protocol\": \"" + protocol + "\", \"id\": \"" + std::string(id.begin(), id.end()) + "\", " + fields + "}")) {
        const DWORD e = GetLastError();
        throw Exists(Drive) ? Failed(L"NASに" + what + L"を渡せません：" + WindowsError(e)) : Gone();
    }
    for (ULONGLONG since = GetTickCount64();; Sleep(200)) {
        if (cancel) throw Cancelled{};
        Status status = ReadStatus(request.folder);
        if (!status.empty() && !request.answered) { request.answered = true; since = GetTickCount64(); }
        // 透過を知らない1.11以前と、監査を知らない1.13以前のワーカーは、変換の返事として失敗を返す
        if (!status.empty() && status[L"protocol"] != std::wstring(protocol.begin(), protocol.end()))
            throw NasUnavailable{L"NASのworker-pythonが古いため、", std::wstring(protocol == AuditProtocol ? L"音源の監査には、worker-python 1.14以降が必要です。" : L"透過には、worker-python 1.12以降が必要です。") + Rest, true};
        if (status[L"state"] == L"completed") return status;
        if (status[L"state"] == L"failed") throw Failed(L"NASからの知らせ：" + status[L"error"]);
        if (!Exists(request.folder)) throw Exists(Drive) ? Failed(L"依頼のフォルダーが、途中で消えました") : Gone();
        const ULONGLONG waited = GetTickCount64() - since;
        if (!request.answered && waited >= nas.answer) throw NasUnavailable{L"NASが応答しないため、", std::wstring(L"依頼から15秒たっても、NASのworker-pythonから返事がありません。") + Rest, true};
        if (request.answered && waited >= nas.finish) {
            const std::wstring limit = nas.finish > 300000 ? std::to_wstring(nas.finish / 60000) + L"分" : L"5分";   // テストでは短くするので、既定の長さで書く
            throw NasUnavailable{limit + L"たっても終わらない画像は、", L"NASでの変換が" + limit + L"たっても終わらないので、取り消しました。", false};
        }
    }
}

// 画像を渡して頼む
Status AskImage(Request& request, const std::string& protocol, const std::string& fields, const std::wstring& png, const std::vector<BYTE>& icc, Size size, const std::atomic<bool>& cancel) {
    Open(request);
    const std::wstring part = request.folder + L"\\~input.png";
    const bool sent = Send(png, part, icc, cancel);
    const DWORD error = GetLastError();
    if (cancel) throw Cancelled{};
    if (!sent) throw Exists(Drive) ? Failed(L"NASに画像を渡せません：" + WindowsError(error)) : Gone();
    if (!MoveFileW(part.c_str(), (request.folder + L"\\input.png").c_str())) {
        const DWORD e = GetLastError();
        throw Exists(Drive) ? Failed(L"NASに画像を渡せません：" + WindowsError(e)) : Gone();
    }
    return Ask(request, protocol, fields + ", \"width\": " + std::to_string(size.w) + ", \"height\": " + std::to_string(size.h), L"画像", cancel);
}
}

bool NasCan(Format format) { return format == Format::Webp || format == Format::Avif || format == Format::Smaller; }

Saved NasSave(Nas& nas, const std::wstring& in, const std::wstring& out, Size size, Format format, const std::wstring& source, const std::atomic<bool>& cancel) {
    CheckSize(size);
    Request request{nas, NewFolder()};
    // 縮小はここで済ませ、NASには最終寸法のPNGを渡す
    struct Temporary { std::wstring path; ~Temporary() { DeleteFileW(path.c_str()); } } final{in + L".nas.png"};
    try { SaveFinal(in, final.path, size, Format::Png, source); }
    catch (const ImageError& e) { throw Failed(L"NASに渡す画像を作れません：" + e.message); }
    const std::string name = format == Format::Webp ? "webp" : format == Format::Avif ? "avif" : "smaller";
    Status status = AskImage(request, SaveProtocol, "\"format\": \"" + name + "\"", final.path, ReadIcc(source), size, cancel);

    const bool webp = status[L"output"] == L"output.webp";
    if ((!webp && status[L"output"] != L"output.avif") || (webp && format == Format::Avif) || (!webp && format == Format::Webp)) throw Failed(L"NASからの知らせが正しくありません");
    auto bytes = [&](bool w) { return (size_t)wcstoull(status[w ? L"webp_bytes" : L"avif_bytes"].c_str(), nullptr, 10); };
    Receive(request.folder + L"\\" + status[L"output"], out, bytes(webp), cancel);
    bool good = false;
    try { good = ReadSize(out) == size; } catch (const ImageError&) {}
    if (!good) throw Failed(L"NASが作った画像を読めません");
    request.received = true;
    auto label = [](bool w) { return std::wstring(w ? L"WebP" : L"AVIF"); };
    std::wstring note = label(webp) + L" " + FileSize(bytes(webp));
    if (format == Format::Smaller) note += L"（" + (status[L"note"].empty() ? label(!webp) + L"は" + FileSize(bytes(!webp)) : status[L"note"]) + L"）";
    return {webp ? Format::Webp : Format::Avif, note};
}

Masked NasMask(Nas& nas, const std::wstring& png, const std::wstring& mask, Size size, const std::wstring& model, const std::atomic<bool>& cancel) {
    try {
        CheckSize(size);
        Request request{nas, NewFolder()};
        Status status = AskImage(request, CutoutProtocol, "\"model\": \"" + std::string(model.begin(), model.end()) + "\"", png, {}, size, cancel);
        if (status[L"output"] != L"mask.png") throw Failed(L"NASからの知らせが正しくありません");
        Receive(request.folder + L"\\mask.png", mask, wcstoull(status[L"mask_bytes"].c_str(), nullptr, 10), cancel);
        try { ReadSize(mask); } catch (const ImageError&) { throw Failed(L"NASが作ったマスクを読めません"); }
        request.received = true;
        return {status[L"device"] != L"gpu", status[L"note"]};
    } catch (NasUnavailable e) {
        for (std::wstring* s : {&e.shown, &e.detail})
            for (size_t i; (i = s->find(L"変換")) != std::wstring::npos;) s->replace(i, 2, L"透過");
        e.cutout = true;
        throw e;
    }
}

namespace {
std::string Quote(const std::wstring& s) {
    std::string out = "\"";
    char code[8];
    for (wchar_t c : s) {
        if (c >= 32 && c < 127 && c != L'"' && c != L'\\') { out += (char)c; continue; }
        snprintf(code, sizeof(code), "\\u%04x", (unsigned)c);
        out += code;
    }
    return out + "\"";
}

// 音源を、変えずにそのまま写す
void SendFile(const std::wstring& from, const std::wstring& folder, const std::atomic<bool>& cancel) {
    File in(from, GENERIC_READ, OPEN_EXISTING);
    LARGE_INTEGER size;
    if (!in.ok() || !GetFileSizeEx(in.h, &size)) throw AuditFailed{L"音源を開けません：" + WindowsError(GetLastError())};
    if ((unsigned long long)size.QuadPart > MaxAudio) throw AuditFailed{L"2GBを超える音源は、A:\\ に写せません。A:\\ に置いたものなら監査できます"};
    ULARGE_INTEGER room;
    if (!GetDiskFreeSpaceExW(folder.c_str(), &room, nullptr, nullptr)) throw Gone();
    if (room.QuadPart < (unsigned long long)size.QuadPart + SpareRoom)
        throw AuditFailed{L"A:\\ の空きが足りません（音源は" + FileSize((size_t)size.QuadPart) + L"、空きは" + FileSize((size_t)room.QuadPart) + L"）"};
    const std::wstring part = folder + L"\\~input.bin";
    auto lost = [] { const DWORD e = GetLastError(); return Exists(Drive) ? Failed(L"NASに音源を渡せません：" + WindowsError(e)) : Gone(); };
    {
        File out(part, GENERIC_WRITE, CREATE_ALWAYS);
        if (!out.ok()) throw lost();
        std::vector<BYTE> buffer(1 << 20);
        for (DWORD n = 0, written = 0;;) {
            if (cancel) throw Cancelled{};
            if (!ReadFile(in.h, buffer.data(), (DWORD)buffer.size(), &n, nullptr)) throw AuditFailed{L"音源を読めません：" + WindowsError(GetLastError())};
            if (!n) break;
            if (!WriteFile(out.h, buffer.data(), n, &written, nullptr) || written != n) throw lost();
        }
    }
    if (!MoveFileW(part.c_str(), (folder + L"\\input.bin").c_str())) throw lost();
}

std::vector<BYTE> Take(const Request& request, const std::wstring& name, unsigned long long size, const std::atomic<bool>& cancel) {
    File in(request.folder + L"\\" + name, GENERIC_READ, OPEN_EXISTING);
    std::vector<BYTE> data;
    if (in.ok() && size && size <= 512u << 20) data.resize((size_t)size);
    for (size_t at = 0; at < data.size();) {
        if (cancel) throw Cancelled{};
        DWORD n = 0;
        if (!ReadFile(in.h, data.data() + at, (DWORD)std::min<size_t>(1 << 20, data.size() - at), &n, nullptr) || !n) { data.clear(); break; }
        at += n;
    }
    if (data.empty()) throw Exists(Drive) ? Failed(L"NASの結果を受け取れません") : Gone();
    return data;
}

// 監査では、NASが失敗と答えたものはその音源の問題として、理由だけを出す
template<class F> auto Auditing(F work) {
    try { return work(); }
    catch (NasUnavailable e) {
        const std::wstring told = L"NASからの知らせ：";
        if (!e.detail.compare(0, told.size(), told)) throw AuditFailed{e.detail.substr(told.size())};
        for (std::wstring* s : {&e.shown, &e.detail}) {
            for (size_t i; (i = s->find(L"変換")) != std::wstring::npos;) s->replace(i, 2, L"監査");
            for (size_t i; (i = s->find(L"画像")) != std::wstring::npos;) s->replace(i, 2, L"音源");
        }
        throw e;
    }
}
}

Audited NasAudit(Nas& nas, const std::wstring& file, const std::atomic<bool>& cancel) {
    return Auditing([&] {
        Request request{nas, NewFolder()};
        Open(request);
        std::string fields = "\"operation\": \"audit\", ";
        if (!_wcsnicmp(file.c_str(), Drive.c_str(), Drive.size())) {
            std::wstring relative = file.substr(Drive.size());
            std::replace(relative.begin(), relative.end(), L'\\', L'/');
            fields += "\"path\": " + Quote(relative);
        } else {
            SendFile(file, request.folder, cancel);
            fields += "\"input\": \"input.bin\"";
        }
        Status status = Ask(request, AuditProtocol, fields, L"音源", cancel);
        auto bytes = [&](const wchar_t* key) { return wcstoull(status[key].c_str(), nullptr, 10); };
        const auto json = Take(request, L"result.json", bytes(L"result_bytes"), cancel);
        Audited done{std::string(json.begin(), json.end()), Take(request, L"features.npz", bytes(L"features_bytes"), cancel)};
        request.received = true;
        return done;
    });
}

std::string NasCompare(Nas& nas, const std::vector<const std::vector<BYTE>*>& features, const std::atomic<bool>& cancel) {
    return Auditing([&] {
        Request request{nas, NewFolder()};
        Open(request);
        for (size_t i = 0; i < features.size(); ++i) {
            if (cancel) throw Cancelled{};
            if (!Place(request.folder, L"features-" + std::to_wstring(i) + L".npz", std::string(features[i]->begin(), features[i]->end())))
                throw Exists(Drive) ? Failed(L"NASに比較のデータを渡せません：" + WindowsError(GetLastError())) : Gone();
        }
        Status status = Ask(request, AuditProtocol, "\"operation\": \"compare\", \"count\": " + std::to_string(features.size()), L"比較のデータ", cancel);
        const auto json = Take(request, L"result.json", wcstoull(status[L"result_bytes"].c_str(), nullptr, 10), cancel);
        request.received = true;
        return std::string(json.begin(), json.end());
    });
}

void NasCleanUp(Nas& nas) {
    auto& left = nas.left;
    auto gone = [](const std::wstring& folder) { return !Exists(folder); };
    for (const ULONGLONG start = GetTickCount64(); GetTickCount64() - start < 6000; Sleep(100)) {   // ワーカーは5秒以内に消す決まり
        left.erase(std::remove_if(left.begin(), left.end(), gone), left.end());
        if (left.empty()) return;
    }
    for (const auto& folder : left) Delete(folder);
    left.clear();
}
