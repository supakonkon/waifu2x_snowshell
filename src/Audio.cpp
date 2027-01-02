#include "Audio.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <atomic>
#include <memory>
#include <thread>
#include "Json.h"
#include "Nas.h"

namespace {
enum { ID_LIST = 100, ID_COUNT, ID_CLEAR, ID_START, ID_STOP, ID_SAVE, ID_PROGRESS, ID_STATUS, ID_NOTE, ID_GRAPH, ID_TITLE, ID_SUMMARY, ID_DETAIL, ID_LINE };
const UINT WM_RESULT = WM_APP + 1, WM_COMPARED = WM_APP + 2, WM_FINISHED = WM_APP + 3, WM_SELECTED = WM_APP + 4;
const int Panel = 336, MaxCurves = 6;
const size_t MaxCompare = 32;   // worker-python と同じ
const COLORREF Gray = RGB(107, 107, 107), Ink = RGB(32, 32, 32), Green = RGB(16, 124, 16), Red = RGB(192, 32, 32), Orange = RGB(176, 88, 0), Blue = RGB(0, 95, 184);
const COLORREF Curves[MaxCurves] = {RGB(0, 95, 184), RGB(209, 84, 0), RGB(16, 124, 16), RGB(150, 60, 160), RGB(180, 20, 60), RGB(90, 90, 90)};

enum class Step { Waiting, Working, Done, Failed };
struct Item {
    unsigned id;
    std::wstring path, error;
    Step step = Step::Waiting;
    Json result, comparison;          // 比較していなければcomparisonはNull
    std::string raw;                  // 保存するJSON
    std::vector<BYTE> features;
    std::wstring against;             // 比較の相手の名前
};
struct Result { unsigned id; bool working = false; std::wstring error; std::string raw; Json json; std::vector<BYTE> features; };
struct Compared { std::vector<unsigned> ids; std::string raw; Json json; std::wstring error; };
struct Finished { std::wstring problem, detail; bool cancelled; };

HWND page;
HFONT font, headingFont, emptyFont;
int dpi = 96;
std::vector<Item> items;
unsigned nextId = 0;
std::thread worker;
std::atomic<bool> cancel{false};
bool running = false, closing = false, compared = false;
std::string comparisonRaw;
std::vector<std::wstring> comparisonFiles;
std::wstring comparisonError;
size_t doneNow = 0, allNow = 0;
ULONGLONG switchedAt = 0;
HWND tip;
bool noteWarns = false;

HWND Get(int id) { return GetDlgItem(page, id); }
int Px(int v) { return MulDiv(v, dpi, 96); }
std::wstring Name(const std::wstring& path) { return path.substr(path.find_last_of(L'\\') + 1); }

std::wstring Number(double v, int digits) {
    wchar_t s[32];
    swprintf(s, 32, L"%.*f", digits, v);
    return s;
}
// 1kHz単位。余分な0は出さない
std::wstring Khz(double hz) {
    std::wstring s = Number(hz / 1000, 1);
    if (s.size() > 2 && !s.compare(s.size() - 2, 2, L".0")) s.resize(s.size() - 2);
    return s + L"kHz";
}
std::wstring Kbps(const Json& bps) { return bps ? Number(bps.number / 1000, 0) + L"kbps" : L"不明"; }

std::wstring Codec(const Json& format) {
    const std::wstring c = format[L"codec"].text, profile = format[L"profile"].text;
    if (c == L"aac") return profile.find(L"HE-AAC") == 0 ? L"HE-AAC" : L"AAC";
    for (auto& k : std::initializer_list<std::pair<const wchar_t*, const wchar_t*>>{{L"mp3", L"MP3"}, {L"opus", L"Opus"}, {L"vorbis", L"Vorbis"}, {L"flac", L"FLAC"}, {L"alac", L"ALAC"}})
        if (c == k.first) return k.second;
    if (!c.compare(0, 4, L"pcm_")) return L"PCM";
    std::wstring upper = c;
    for (wchar_t& x : upper) x = towupper(x);
    return upper;
}

bool Measured(const Item& i) { return i.step == Step::Done && i.result[L"bandwidth"][L"state"].text == L"measured"; }

// 校正した圧縮条件のうち、帯域の傾向が合うもの。例：MP3 160～192kbps級
std::wstring ReferenceClass(const Item& i, const wchar_t* codec, const wchar_t* label) {
    double lo = 0, hi = 0;
    for (const Json& c : i.result[L"reference_classes"].items) {
        if (c[L"codec"].text != codec) continue;
        const double k = c[L"kbps"].number;
        lo = lo ? std::min(lo, k) : k;
        hi = std::max(hi, k);
    }
    if (!hi) return L"";
    return std::wstring(label) + L" " + (lo < hi ? Number(lo, 0) + L"～" : L"") + Number(hi, 0) + L"kbps級";
}

// 実効の帯域。幅があるときは範囲で出す
std::wstring Effective(const Item& i, double times) {
    const Json& b = i.result[L"bandwidth"];
    const Json& range = b[L"range_hz"];
    if (b[L"confidence"].text == L"low" && range.items.size() == 2) {
        const std::wstring lo = Khz(range.items[0].number * times);
        return lo.substr(0, lo.size() - 3) + L"～" + Khz(range.items[1].number * times);
    }
    return Khz(b[L"effective_hz"].number * times);
}

std::wstring Verdict(const Item& i) {
    const std::wstring& v = i.result[L"verdict"].text;
    return v == L"good" ? L"帯域良好" : v == L"limited" ? L"帯域制限あり" : v == L"weak_high" ? L"高域信号不足" : L"判定不能";
}

std::wstring CompareText(const Item& i) {
    const std::wstring& s = i.comparison[L"state"].text;
    return s == L"best" ? L"高域が最も残る" : s == L"behind" ? L"高域で劣る" : s == L"equal" ? L"実効帯域同等" : s == L"undecided" ? L"未確定" : s == L"alone" ? L"比較相手なし" : L"";
}

std::wstring Cell(const Item& i, int column) {
    if (column == 0) return Name(i.path);
    if (i.step != Step::Done) {
        if (column != 1) return L"";
        return i.step == Step::Waiting ? L"待機" : i.step == Step::Working ? L"監査中" : L"失敗：" + i.error;
    }
    const Json& f = i.result[L"format"];
    switch (column) {
    case 1: return Verdict(i);
    case 2: return Measured(i) ? Effective(i, 1) : L"—";
    case 3: return Measured(i) ? Effective(i, 2) : L"—";
    case 4: return CompareText(i);
    case 5: return Codec(f);
    case 6: return Kbps(f[L"bitrate_bps"]);
    case 7: return Khz(f[L"sample_rate_hz"].number);
    case 8: {
        const std::wstring c = ReferenceClass(i, L"mp3", L"MP3");
        return c.empty() ? L"—" : c;
    }
    case 9: return i.result[L"warnings"].items.empty() ? L"" : std::to_wstring(i.result[L"warnings"].items.size()) + L"件";
    }
    return L"";
}

COLORREF CellColor(const Item& i, int column) {
    if (i.step == Step::Failed && column == 1) return Red;
    if (i.step == Step::Working && column == 1) return Blue;
    if (i.step != Step::Done) return column ? Gray : Ink;
    const std::wstring v = i.result[L"verdict"].text, c = i.comparison[L"state"].text;
    if (column == 1) return v == L"good" ? Green : v == L"limited" ? Orange : Gray;
    if (column == 4) return c == L"best" ? Green : c == L"behind" ? Orange : Gray;
    if (column == 9) return Orange;
    return Ink;
}

void SetLine(int id, const std::wstring& s, std::wstring full) {
    SetWindowTextW(Get(id), s.c_str());
    TTTOOLINFOW tool = {};
    tool.uFlags = TTF_IDISHWND;
    tool.cbSize = sizeof(tool);
    tool.hwnd = page;
    tool.uId = (UINT_PTR)Get(id);
    tool.lpszText = &full[0];
    SendMessageW(tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
}
void Status(const std::wstring& s, const std::wstring& full = L"") { SetLine(ID_STATUS, s, full); }
void Note(const std::wstring& s, bool warn = false, const std::wstring& full = L"") {
    noteWarns = warn;
    SetLine(ID_NOTE, s, full);
    InvalidateRect(Get(ID_NOTE), nullptr, TRUE);
}
const wchar_t* Where = L"NASのworker-pythonで監査";

size_t Count(Step step) {
    size_t n = 0;
    for (const Item& i : items) n += i.step == step;
    return n;
}

// 選んでいる行。なければ、最初の済んだもの
std::vector<size_t> Shown() {
    std::vector<size_t> out;
    for (size_t i = 0; i < items.size(); ++i) if (ListView_GetItemState(Get(ID_LIST), (int)i, LVIS_SELECTED)) out.push_back(i);
    return out;
}

// グラフに重ねるもの。1件も選んでいなければ、先頭から
std::vector<size_t> Drawn() {
    std::vector<size_t> out;
    std::vector<size_t> from = Shown();
    if (from.empty()) for (size_t i = 0; i < items.size(); ++i) from.push_back(i);
    for (size_t i : from) if (Measured(items[i]) && out.size() < MaxCurves) out.push_back(i);
    return out;
}

void ShowDetail() {
    const auto shown = Shown();
    const Item* i = nullptr;
    if (!shown.empty()) i = &items[shown[0]];
    else for (const Item& x : items) if (x.step == Step::Done) { i = &x; break; }
    std::wstring title, summary, text;
    auto line = [&](const std::wstring& s) { text += s + L"\r\n"; };
    if (!i) {
        title = L"監査の結果";
        summary = items.empty() ? L"" : L"「監査開始」で始めます";
    } else if (i->step != Step::Done) {
        title = i->step == Step::Failed ? L"監査できませんでした" : i->step == Step::Working ? L"監査中" : L"待機";
        summary = Name(i->path);
        text = i->error;
    } else {
        const Json &r = i->result, &f = r[L"format"], &b = r[L"bandwidth"], &cut = b[L"cutoff"], &peak = r[L"peak"];
        title = Verdict(*i);
        summary = Codec(f) + L" " + Kbps(f[L"bitrate_bps"]) + L" / " + Khz(f[L"sample_rate_hz"].number) + L"\n→ " +
            (Measured(*i) ? L"実効" + Effective(*i, 1) + L"・" + Effective(*i, 2) + L"帯域相当" : L"音のある部分が足りず、判定不能");
        line(Name(i->path));
        line(L"");
        if (i->comparison) {
            line(L"■ 比較：" + CompareText(*i) + (i->against.empty() ? L"" : L"（相手：" + i->against + L"）"));
            for (const Json& x : i->comparison[L"reasons"].items) line(L"・" + x.text);
            line(L"");
        }
        line(L"■ 判定の理由");
        for (const Json& x : r[L"reasons"].items) line(L"・" + x.text);
        if (!r[L"warnings"].items.empty()) {
            line(L"");
            line(L"■ 注意");
            for (const Json& x : r[L"warnings"].items) line(L"・" + x.text);
        }
        line(L"");
        line(L"■ 測定値");
        if (Measured(*i)) {
            const auto& range = b[L"range_hz"].items;
            line(L"実効周波数：" + Khz(b[L"effective_hz"].number) + (range.size() == 2 && range[0].number < range[1].number ? L"（" + Khz(range[0].number) + L"～" + Khz(range[1].number) + L"）" : L""));
            line(L"20kHzへの帯域到達率：" + Number(b[L"reference_percent"].number, 0) + L"%（音質ではない）");
            const std::wstring& s = cut[L"state"].text;
            line(L"遮断：" + (s == L"detected" ? Khz(cut[L"hz"].number) : std::wstring(s == L"not_detected" ? L"未検出" : L"判定不能")));
            const std::wstring& c = b[L"confidence"].text;
            line(std::wstring(L"確かさ：") + (c == L"high" ? L"高" : c == L"medium" ? L"中" : L"低"));
        }
        line(L"帯域ごとの強さ（全体比）：");
        for (const Json& x : r[L"bands"].items)
            line(L"　" + Number(x[L"from_hz"].number / 1000, 0) + L"～" + Number(x[L"to_hz"].number / 1000, 0) + L"kHz：" + (x[L"db"] ? Number(x[L"db"].number, 1) + L"dB" : L"N/A"));
        line(L"音のある部分：" + Number(r[L"signal_seconds"].number, 1) + L"秒（" + Number(r[L"signal_ratio"].number * 100, 0) + L"%）");
        line(L"トゥルーピーク：" + (peak[L"true_peak_dbtp"] ? Number(peak[L"true_peak_dbtp"].number, 1) + L"dBTP" : std::wstring(L"—")));
        line(L"0dBFS超え：" + Number(peak[L"over_samples"].number, 0) + L"サンプル、平らな頭：" + Number(peak[L"flat_samples"].number, 0) + L"サンプル");
        line(L"");
        line(L"■ 帯域の傾向が近い圧縮");
        bool any = false;
        for (auto& k : std::initializer_list<std::pair<const wchar_t*, const wchar_t*>>{{L"mp3", L"MP3"}, {L"aac", L"AAC"}, {L"vorbis", L"Vorbis"}}) {
            const std::wstring c = ReferenceClass(*i, k.first, k.second);
            if (!c.empty()) { line(L"・" + c); any = true; }
        }
        line(any ? L"校正v" + r[L"version"].text + L"の条件（CBR、FFmpegのlibmp3lameなど）と、途切れる周波数だけを比べたもの。実際のビットレートや聴こえ方ではない" : std::wstring(L"識別できません"));
    }
    SetWindowTextW(Get(ID_TITLE), title.c_str());
    SetWindowTextW(Get(ID_SUMMARY), summary.c_str());
    SetWindowTextW(Get(ID_DETAIL), text.c_str());
    InvalidateRect(Get(ID_GRAPH), nullptr, FALSE);
}

bool NeedsCompare() { return !compared && Count(Step::Done) > 1; }

void RefreshControls() {
    const HWND focus = GetFocus();
    EnableWindow(Get(ID_START), !running && !items.empty());
    EnableWindow(Get(ID_CLEAR), !running && !items.empty());
    EnableWindow(Get(ID_SAVE), !running && Count(Step::Done));
    EnableWindow(Get(ID_STOP), running && !cancel);
    ShowWindow(Get(running ? ID_START : ID_STOP), SW_HIDE);
    ShowWindow(Get(running ? ID_STOP : ID_START), SW_SHOW);
    SetWindowTextW(Get(ID_COUNT), items.empty() ? L"" : (std::to_wstring(items.size()) + L" 件").c_str());
    if (focus && IsChild(page, focus) && !(IsWindowEnabled(focus) && IsWindowVisible(focus))) SetFocus(Get(ID_LIST));
}

void ShowProgress() {
    SendMessageW(Get(ID_PROGRESS), PBM_SETRANGE32, 0, (LPARAM)std::max<size_t>(1, allNow));
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, doneNow, 0);
    if (!cancel) Status(doneNow < allNow ? L"監査 " + std::to_wstring(doneNow) + L" / " + std::to_wstring(allNow) : std::wstring(L"比較しています"));
}

void ForgetComparison() {
    compared = false;
    comparisonRaw.clear();
    comparisonFiles.clear();
    for (Item& i : items) { i.comparison = Json(); i.against.clear(); }
}

void Changed() {
    ListView_SetItemCountEx(Get(ID_LIST), (int)items.size(), LVSICF_NOSCROLL);
    InvalidateRect(Get(ID_LIST), nullptr, TRUE);
    RefreshControls();
    ShowDetail();
}

void AddFolder(const std::wstring& path, std::vector<std::wstring>& out) {
    WIN32_FIND_DATAW d;
    HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &d);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = d.cFileName;
        if (name == L"." || name == L".." || d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) AddFolder(path + L"\\" + name, out);
        else if (IsAudio(name)) out.push_back(path + L"\\" + name);
    } while (FindNextFileW(find, &d));
    FindClose(find);
}

void Start() {
    std::vector<std::pair<unsigned, std::wstring>> jobs;
    const bool again = !Count(Step::Waiting) && !Count(Step::Failed) && !NeedsCompare();   // すべて済んでいれば、最初からやり直す
    for (Item& i : items) {
        if (i.step == Step::Done && !again) continue;
        i.step = Step::Waiting;
        i.error.clear();
        jobs.push_back({i.id, i.path});
    }
    ForgetComparison();
    // 比べるデータは、前に済んだものも含めて、一覧の順に並べる
    std::vector<std::pair<unsigned, std::shared_ptr<std::vector<BYTE>>>> ready;
    for (const Item& i : items) ready.push_back({i.id, i.step == Step::Done ? std::make_shared<std::vector<BYTE>>(i.features) : nullptr});
    cancel = false;
    running = true;
    doneNow = 0;
    allNow = jobs.size();
    switchedAt = GetTickCount64();
    Note(Where);
    Changed();
    ShowProgress();
    worker = std::thread([jobs, ready]() mutable {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Nas nas;
        nas.finish = 900000;
        auto done = std::make_unique<Finished>();
        auto post = [](UINT message, auto& data) { if (PostMessageW(page, message, 0, (LPARAM)data.get())) data.release(); };
        try {
            for (const auto& job : jobs) {
                auto start = std::make_unique<Result>();
                start->id = job.first;
                start->working = true;
                post(WM_RESULT, start);
                auto r = std::make_unique<Result>();
                r->id = job.first;
                try {
                    Audited a = NasAudit(nas, job.second, cancel);
                    if (!ReadJson(FromUtf8(a.json), r->json) || r->json.type != Json::Object) r->error = L"NASの結果を読めません";
                    else {
                        r->raw = std::move(a.json);
                        for (auto& x : ready) if (x.first == job.first) x.second = std::make_shared<std::vector<BYTE>>(a.features);
                        r->features = std::move(a.features);
                    }
                }
                catch (const AuditFailed& e) { r->error = e.message; }
                catch (const NasUnavailable& e) { if (e.rest) throw; r->error = e.detail; }
                catch (const std::bad_alloc&) { r->error = L"メモリが足りません"; }
                post(WM_RESULT, r);
            }
            std::vector<const std::vector<BYTE>*> features;
            auto c = std::make_unique<Compared>();
            for (const auto& x : ready) if (x.second) { features.push_back(x.second.get()); c->ids.push_back(x.first); }
            if (features.size() > MaxCompare) c->error = L"比べられるのは" + std::to_wstring(MaxCompare) + L"件までです。一覧を減らして、もう一度開始してください";
            else if (features.size() > 1) {
                try {
                    c->raw = NasCompare(nas, features, cancel);
                    if (!ReadJson(FromUtf8(c->raw), c->json) || c->json[L"items"].items.size() != c->ids.size()) c->error = L"NASの結果を読めません";
                }
                catch (const AuditFailed& e) { c->error = e.message; }
                catch (const NasUnavailable& e) { if (e.rest) throw; c->error = e.detail; }
            }
            if (features.size() > 1) post(WM_COMPARED, c);
        }
        catch (const Cancelled&) {}
        catch (const NasUnavailable& e) { done->problem = e.shown + L"監査できません"; done->detail = e.detail; }
        catch (const std::exception&) { done->problem = L"メモリが足りません"; }
        NasCleanUp(nas);
        if (SUCCEEDED(com)) CoUninitialize();
        post(WM_FINISHED, done);
    });
}

void Save() {
    std::vector<wchar_t> path(32768);
    lstrcpyW(path.data(), L"音源監査.json");
    OPENFILENAMEW o = {};
    o.lStructSize = sizeof(o);
    o.hwndOwner = GetAncestor(page, GA_ROOT);
    o.lpstrFilter = L"JSON\0*.json\0";
    o.lpstrFile = path.data();
    o.nMaxFile = (DWORD)path.size();
    o.lpstrDefExt = L"json";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&o)) return;
    for (const Item& i : items) if (!_wcsicmp(i.path.c_str(), path.data())) return Status(L"一覧にある音源には上書きできません");
    auto quote = [](const std::wstring& s) {
        std::wstring t = L"\"";
        for (wchar_t c : s) {
            if (c == L'"' || c == L'\\') t += L'\\';
            if (c >= 32) t += c;
        }
        t += L'"';
        std::string u(WideCharToMultiByte(CP_UTF8, 0, t.c_str(), (int)t.size(), nullptr, 0, nullptr, nullptr), 0);
        WideCharToMultiByte(CP_UTF8, 0, t.c_str(), (int)t.size(), &u[0], (int)u.size(), nullptr, nullptr);
        return u;
    };
    std::string out = "{\"files\": [";
    bool first = true;
    for (const Item& i : items) {
        if (i.step != Step::Done && i.step != Step::Failed) continue;
        out += std::string(first ? "" : ",") + "\n{\"file\": " + quote(i.path) + (i.step == Step::Done ? ", \"result\": " + i.raw : ", \"error\": " + quote(i.error)) + "}";
        first = false;
    }
    out += "\n]";
    if (!comparisonRaw.empty()) {
        out += ",\n\"compared_files\": [";
        for (size_t i = 0; i < comparisonFiles.size(); ++i) out += (i ? ", " : "") + quote(comparisonFiles[i]);
        out += "],\n\"comparison\": " + comparisonRaw;
    }
    out += "}\n";
    HANDLE h = CreateFileW(path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n = 0, error = 0;
    if (h == INVALID_HANDLE_VALUE || !WriteFile(h, out.data(), (DWORD)out.size(), &n, nullptr) || n != out.size()) error = GetLastError();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    Status(error ? L"保存できません：" + WindowsError(error) : L"保存しました：" + Name(path.data()), path.data());
}

// スペクトル。横軸は周波数、縦軸は100Hzごとの強さ。
void DrawGraph(HDC screen, RECT r) {
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, r.right, r.bottom);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap), oldFont = SelectObject(dc, font);
    FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    const auto drawn = Drawn();
    const RECT box = {Px(40), Px(10), r.right - Px(12), r.bottom - Px(24)};
    if (drawn.empty() || box.right - box.left < Px(60) || box.bottom - box.top < Px(40)) {
        SetTextColor(dc, Gray);
        DrawTextW(dc, L"監査が済むと、ここに周波数スペクトルを重ねて表示します", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        double top = 24000, high = -200;
        auto gain = [&](const Item& i) { return i.comparison[L"gain_db"].number; };
        for (size_t d : drawn) {
            const Json& s = items[d].result[L"spectrum"];
            top = std::max(top, s[L"step_hz"].number * (double)s[L"db"].items.size());
            for (const Json& v : s[L"db"].items) high = std::max(high, v.number + gain(items[d]));
        }
        const int ceiling = (int)std::ceil((high + 3) / 20) * 20, bottom = std::min(ceiling - 100, -120);
        auto x = [&](double hz) { return box.left + (int)((box.right - box.left) * hz / top + 0.5); };
        auto y = [&](double db) { return box.top + (int)((box.bottom - box.top) * (ceiling - std::max((double)bottom, std::min((double)ceiling, db))) / (ceiling - bottom) + 0.5); };
        auto stroke = [&](int style, int width, COLORREF color, auto draw) {
            HPEN pen = CreatePen(style, width, color);
            HGDIOBJ old = SelectObject(dc, pen);
            draw();
            SelectObject(dc, old);
            DeleteObject(pen);
        };
        SetTextColor(dc, Gray);
        stroke(PS_SOLID, 1, RGB(232, 232, 232), [&] {
            const int step = top > 30000 ? 8000 : 4000;
            for (int hz = 0; hz <= top; hz += step) {
                MoveToEx(dc, x(hz), box.top, nullptr); LineTo(dc, x(hz), box.bottom);
                RECT t = {x(hz) - Px(30), box.bottom + Px(3), x(hz) + Px(30), r.bottom};
                if (t.right > r.right) OffsetRect(&t, r.right - t.right, 0);
                DrawTextW(dc, (std::to_wstring(hz / 1000) + (hz ? L"k" : L"")).c_str(), -1, &t, (t.right == r.right ? DT_RIGHT : DT_CENTER) | DT_SINGLELINE);
            }
            for (int db = ceiling; db >= bottom; db -= 20) {
                MoveToEx(dc, box.left, y(db), nullptr); LineTo(dc, box.right, y(db));
                RECT t = {0, y(db) - Px(9), box.left - Px(5), y(db) + Px(9)};
                DrawTextW(dc, (db == ceiling ? L"dB" : std::to_wstring(db)).c_str(), -1, &t, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
        });
        stroke(PS_DOT, 1, RGB(150, 150, 150), [&] { MoveToEx(dc, x(20000), box.top, nullptr); LineTo(dc, x(20000), box.bottom); });
        for (size_t k = drawn.size(); k-- > 0;) {   // 先頭のものを一番上に描く
            const Item& i = items[drawn[k]];
            const Json &s = i.result[L"spectrum"], &b = i.result[L"bandwidth"];
            std::vector<POINT> line;
            for (size_t n = 0; n < s[L"db"].items.size(); ++n) line.push_back({x((n + 0.5) * s[L"step_hz"].number), y(s[L"db"].items[n].number + gain(i))});
            stroke(PS_SOLID, Px(2), Curves[k], [&] { Polyline(dc, line.data(), (int)line.size()); });
            const bool cut = b[L"cutoff"][L"state"].text == L"detected";   // 遮断は実線、そうでない実効の上端は破線
            stroke(cut ? PS_SOLID : PS_DASH, 1, Curves[k], [&] {
                const int at = x(b[L"effective_hz"].number);
                MoveToEx(dc, at, box.top, nullptr); LineTo(dc, at, box.bottom);
            });
        }
        bool shifted = false;
        for (size_t k = 0; k < drawn.size(); ++k) {
            const Item& i = items[drawn[k]];
            const bool cut = i.result[L"bandwidth"][L"cutoff"][L"state"].text == L"detected";
            shifted |= std::fabs(gain(i)) >= 0.1;
            RECT t = {box.left + (box.right - box.left) * 35 / 100, box.top + Px(4 + 17 * (int)k), x(20000) - Px(8), box.top + Px(21 + 17 * (int)k)};
            SetTextColor(dc, Curves[k]);
            DrawTextW(dc, (std::wstring(cut ? L"遮断 " : L"実効 ") + Khz(i.result[L"bandwidth"][L"effective_hz"].number) + L"　" + Name(i.path)).c_str(), -1, &t, DT_RIGHT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        if (shifted) {
            SetTextColor(dc, Gray);
            RECT t = {box.left + Px(6), box.bottom - Px(20), box.right, box.bottom};
            DrawTextW(dc, L"同じ素材どうしは、音量の差を揃えて表示", -1, &t, DT_SINGLELINE);
        }
    }
    FrameRect(dc, &r, GetSysColorBrush(COLOR_3DSHADOW));
    BitBlt(screen, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void DrawEmpty(HDC dc) {
    RECT r;
    GetClientRect(Get(ID_LIST), &r);
    SetBkMode(dc, TRANSPARENT);
    const int middle = r.bottom / 2 + Px(10);
    RECT line = {0, middle - Px(28), r.right, middle};
    HGDIOBJ old = SelectObject(dc, emptyFont);
    SetTextColor(dc, Ink);
    DrawTextW(dc, L"音源かフォルダーをここにドロップ", -1, &line, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    OffsetRect(&line, 0, Px(28));
    SelectObject(dc, font);
    SetTextColor(dc, Gray);
    DrawTextW(dc, L"MP3・M4A・WebM・Opus・OGG・FLAC・WAV・MP4 など", -1, &line, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, old);
}

LRESULT Draw(NMLVCUSTOMDRAW* d) {
    switch (d->nmcd.dwDrawStage) {
    case CDDS_PREPAINT: return items.empty() ? CDRF_NOTIFYPOSTPAINT : CDRF_NOTIFYITEMDRAW;
    case CDDS_POSTPAINT: if (items.empty()) DrawEmpty(d->nmcd.hdc); return CDRF_DODEFAULT;
    case CDDS_ITEMPREPAINT: return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
        if (d->nmcd.dwItemSpec < items.size()) d->clrText = CellColor(items[d->nmcd.dwItemSpec], d->iSubItem);
        return CDRF_NEWFONT;
    }
    return CDRF_DODEFAULT;
}

HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, page, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

void Create() {
    const DWORD label = SS_NOPREFIX | SS_CENTERIMAGE;
    Add(L"STATIC", L"", label, ID_COUNT);
    Add(L"BUTTON", L"一覧を空にする", WS_TABSTOP, ID_CLEAR);
    HWND list = Add(WC_LISTVIEWW, L"", LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(list, LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT | LVS_EX_INFOTIP | LVS_EX_LABELTIP);
    const std::pair<const wchar_t*, int> columns[] = {{L"ファイル名", 170}, {L"判定", 90}, {L"実効", 66}, {L"帯域相当", 66}, {L"比較", 100}, {L"形式", 56}, {L"ビットレート", 76}, {L"元の周波数", 76}, {L"近い圧縮", 140}, {L"注意", 44}};
    for (int i = 0; i < 10; ++i) {
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.cx = Px(columns[i].second);
        c.pszText = const_cast<wchar_t*>(columns[i].first);
        ListView_InsertColumn(list, i, &c);
    }
    Add(L"STATIC", L"", SS_OWNERDRAW, ID_GRAPH);
    Add(PROGRESS_CLASSW, L"", 0, ID_PROGRESS);
    Add(L"STATIC", L"", label | SS_ENDELLIPSIS | SS_NOTIFY, ID_STATUS);
    Add(L"STATIC", L"", label | SS_ENDELLIPSIS | SS_NOTIFY, ID_NOTE);
    Add(L"STATIC", L"", 0, ID_LINE);
    SendMessageW(Add(L"STATIC", L"", SS_NOPREFIX, ID_TITLE), WM_SETFONT, (WPARAM)emptyFont, FALSE);
    SendMessageW(Add(L"STATIC", L"", SS_NOPREFIX, ID_SUMMARY), WM_SETFONT, (WPARAM)headingFont, FALSE);
    Add(L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_TABSTOP, ID_DETAIL);
    Add(L"BUTTON", L"結果を保存（JSON）", WS_TABSTOP, ID_SAVE);
    Add(L"BUTTON", L"監査開始", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_START);
    Add(L"BUTTON", L"中止", WS_TABSTOP, ID_STOP);
    tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX, 0, 0, 0, 0, page, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, Px(420));
    SendMessageW(tip, WM_SETFONT, (WPARAM)font, FALSE);
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = page;
    wchar_t empty[] = L"";
    tool.lpszText = empty;
    for (int id : {ID_STATUS, ID_NOTE}) {
        tool.uId = (UINT_PTR)Get(id);
        SendMessageW(tip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
    }
    DragAcceptFiles(page, TRUE);
    Note(Where);
    RefreshControls();
    ShowDetail();
}

void Layout() {
    RECT r;
    GetClientRect(page, &r);
    const int left = r.right - Px(Panel), bottom = r.bottom;
    auto place = [](int id, int x, int y, int cx, int cy) { MoveWindow(Get(id), x, y, cx, cy, TRUE); };
    place(ID_COUNT, Px(16), Px(12), Px(120), Px(28));
    place(ID_CLEAR, left - Px(16 + 112), Px(12), Px(112), Px(28));
    const int room = bottom - Px(48 + 68), list = room * 42 / 100;
    place(ID_LIST, Px(16), Px(48), left - Px(32), list);
    place(ID_GRAPH, Px(16), Px(56) + list, left - Px(32), room - list - Px(8));
    place(ID_PROGRESS, Px(16), bottom - Px(56), left - Px(32), Px(4));
    place(ID_STATUS, Px(16), bottom - Px(46), left - Px(32), Px(18));
    place(ID_NOTE, Px(16), bottom - Px(28), left - Px(32), Px(18));
    place(ID_LINE, left, 0, 1, bottom);
    const int x = left + Px(16), w = Px(304);
    place(ID_TITLE, x, Px(14), w, Px(24));
    place(ID_SUMMARY, x, Px(42), w, Px(42));
    place(ID_DETAIL, x, Px(90), w, bottom - Px(90 + 108));
    place(ID_SAVE, x, bottom - Px(16 + 40 + 40), w, Px(30));
    for (int id : {ID_START, ID_STOP}) place(id, x, bottom - Px(16 + 40), w, Px(40));
    InvalidateRect(Get(ID_GRAPH), nullptr, FALSE);
}

LRESULT CALLBACK Procedure(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_CREATE: page = h; Create(); return 0;
    case WM_SIZE: Layout(); return 0;
    case DM_GETDEFID: return MAKELRESULT(ID_START, DC_HASDEFID);
    case WM_CTLCOLORSTATIC: {
        const int id = GetDlgCtrlID((HWND)lp);
        if (id == ID_LINE) return (LRESULT)GetSysColorBrush(COLOR_3DLIGHT);
        SetBkMode((HDC)wp, TRANSPARENT);
        if (id == ID_NOTE) SetTextColor((HDC)wp, noteWarns ? Orange : Gray);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    case WM_DRAWITEM:
        if (wp == ID_GRAPH) DrawGraph(((DRAWITEMSTRUCT*)lp)->hDC, ((DRAWITEMSTRUCT*)lp)->rcItem);
        return TRUE;
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        std::vector<std::wstring> paths;
        for (UINT i = 0, n = DragQueryFileW(d, 0xffffffff, nullptr, 0); i < n; ++i) {
            std::wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0);
            s.resize(DragQueryFileW(d, i, &s[0], (UINT)s.size()));
            paths.push_back(s);
        }
        DragFinish(d);
        AddAudio(paths);
        SetForegroundWindow(GetAncestor(h, GA_ROOT));
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_START: case ID_STOP: case IDCANCEL:
            // 同じ場所で入れ替わるので、ダブルクリックで逆の操作をしない
            if (LOWORD(wp) != IDCANCEL && GetTickCount64() - switchedAt < GetDoubleClickTime()) break;
            if (LOWORD(wp) == ID_START) { if (!running && !items.empty()) Start(); break; }
            if (running && !cancel) { cancel = true; Status(L"中止しています"); RefreshControls(); }
            break;
        case ID_CLEAR:
            if (running) break;
            items.clear();
            ForgetComparison();
            ListView_SetItemState(Get(ID_LIST), -1, 0, LVIS_SELECTED);
            SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, 0, 0);
            Status(L"");
            Note(Where);
            Changed();
            break;
        case ID_SAVE: if (!running) Save(); break;
        }
        return 0;
    case WM_NOTIFY: {
        auto* n = (NMHDR*)lp;
        if (n->idFrom != ID_LIST) return 0;
        if (n->code == NM_CUSTOMDRAW) return Draw((NMLVCUSTOMDRAW*)lp);
        if (n->code == LVN_GETDISPINFOW) {
            LVITEMW& i = ((NMLVDISPINFOW*)lp)->item;
            if (i.mask & LVIF_TEXT && i.iItem >= 0 && (size_t)i.iItem < items.size()) lstrcpynW(i.pszText, Cell(items[i.iItem], i.iSubItem).c_str(), i.cchTextMax);
        }
        if (n->code == LVN_ITEMCHANGED || n->code == LVN_ODSTATECHANGED) PostMessageW(h, WM_SELECTED, 0, 0);
        if (n->code == LVN_KEYDOWN) {
            const WORD key = ((NMLVKEYDOWN*)lp)->wVKey;
            if (key == L'A' && GetKeyState(VK_CONTROL) < 0) ListView_SetItemState(n->hwndFrom, -1, LVIS_SELECTED, LVIS_SELECTED);
            if (key == VK_DELETE && !running) {
                const auto gone = Shown();
                if (gone.empty()) return 0;
                for (size_t i = gone.size(); i-- > 0;) items.erase(items.begin() + gone[i]);
                ListView_SetItemState(n->hwndFrom, -1, 0, LVIS_SELECTED);
                ForgetComparison();
                Status(NeedsCompare() ? L"一覧が変わりました。「監査開始」で比較だけをやり直します" : L"");
                Changed();
            }
        }
        return 0;
    }
    case WM_SELECTED: {   // 1回の操作で何度も届くので、まとめて1度だけ描く
        MSG m;
        while (PeekMessageW(&m, h, WM_SELECTED, WM_SELECTED, PM_REMOVE)) {}
        ShowDetail();
        return 0;
    }
    case WM_RESULT: {
        std::unique_ptr<Result> r((Result*)lp);
        for (Item& i : items) {
            if (i.id != r->id) continue;
            i.step = r->working ? Step::Working : r->error.empty() ? Step::Done : Step::Failed;
            i.error = r->error;
            i.result = std::move(r->json);
            i.raw = std::move(r->raw);
            i.features = std::move(r->features);
        }
        doneNow += !r->working;
        ShowProgress();
        InvalidateRect(Get(ID_LIST), nullptr, FALSE);
        ShowDetail();
        return 0;
    }
    case WM_COMPARED: {
        std::unique_ptr<Compared> c((Compared*)lp);
        compared = c->error.empty();
        comparisonError = c->error;
        if (!compared) return 0;
        comparisonRaw = std::move(c->raw);
        auto name = [&](size_t k) { for (const Item& i : items) if (k < c->ids.size() && i.id == c->ids[k]) return i.path; return std::wstring(); };
        for (size_t k = 0; k < c->ids.size(); ++k) {
            comparisonFiles.push_back(name(k));
            for (Item& i : items) {
                if (i.id != c->ids[k]) continue;
                i.comparison = c->json[L"items"].items[k];
                if (i.comparison[L"against"]) i.against = Name(name((size_t)i.comparison[L"against"].number));
            }
        }
        InvalidateRect(Get(ID_LIST), nullptr, FALSE);
        ShowDetail();
        return 0;
    }
    case WM_FINISHED: {
        std::unique_ptr<Finished> f((Finished*)lp);
        worker.join();
        running = false;
        switchedAt = GetTickCount64();
        if (closing) { PostMessageW(GetParent(h), WM_CLOSE, 0, 0); return 0; }
        for (Item& i : items) if (i.step == Step::Working) i.step = Step::Waiting;
        const std::wstring count = L"済み " + std::to_wstring(Count(Step::Done)) + L" 件、失敗 " + std::to_wstring(Count(Step::Failed)) + L" 件" + (Count(Step::Waiting) ? L"、待機 " + std::to_wstring(Count(Step::Waiting)) + L" 件" : L"");
        Status((cancel ? L"中止：" : f->problem.empty() ? L"終了：" : L"途中で終了：") + count);
        if (!f->problem.empty()) Note(f->problem, true, f->problem + L"\n" + f->detail);
        else if (!comparisonError.empty()) Note(L"比較できませんでした：" + comparisonError, true, comparisonError);
        comparisonError.clear();
        Changed();
        FlashWindow(GetAncestor(h, GA_ROOT), TRUE);
        return 0;
    }
    }
    return DefWindowProcW(h, message, wp, lp);
}
}

bool IsAudio(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    for (const wchar_t* e : {L".mp3", L".m4a", L".m4b", L".aac", L".webm", L".weba", L".opus", L".ogg", L".oga", L".flac", L".wav", L".w64", L".mp4", L".m4v", L".mov", L".mkv", L".mka", L".aif", L".aiff", L".caf", L".wma", L".ape", L".wv", L".tta", L".ac3", L".eac3"})
        if (!_wcsicmp(name.c_str() + dot, e)) return true;
    return false;
}

void AddAudio(const std::vector<std::wstring>& paths) {
    if (running) { Status(L"監査中は追加できません"); return; }
    std::vector<std::wstring> found;
    unsigned bad = 0;
    for (std::wstring p : paths) {
        std::vector<wchar_t> full(32768);
        if (GetFullPathNameW(p.c_str(), (DWORD)full.size(), full.data(), nullptr)) p = full.data();
        while (p.size() > 3 && p.back() == L'\\') p.pop_back();
        const DWORD attributes = GetFileAttributesW(p.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY && p.size() <= 3)) ++bad;   // ドライブ全体は対象にしない
        else if (attributes & FILE_ATTRIBUTE_DIRECTORY) AddFolder(p, found);
        else if (IsAudio(p)) found.push_back(p);
        else ++bad;
    }
    const size_t before = items.size();
    for (const auto& p : found) {
        bool known = false;
        for (const Item& i : items) known |= !_wcsicmp(i.path.c_str(), p.c_str());
        if (known) continue;
        Item i;
        i.id = ++nextId;
        i.path = p;
        items.push_back(std::move(i));
    }
    if (items.size() > before) ForgetComparison();
    Status(bad ? L"音源ではない " + std::to_wstring(bad) + L" 件を除外" : L"");
    Changed();
}

bool QuitAudio() {
    if (!running) return true;
    closing = true;
    cancel = true;
    Status(L"中止して終了します");
    RefreshControls();
    return false;
}

HWND CreateAudioPage(HWND parent, int pixels, const Fonts& fonts) {
    dpi = pixels;
    font = fonts.normal;
    headingFont = fonts.heading;
    emptyFont = fonts.empty;
    WNDCLASSW c = {};
    c.lpfnWndProc = Procedure;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    c.lpszClassName = L"SnowshellAudio";
    RegisterClassW(&c);
    return CreateWindowExW(WS_EX_CONTROLPARENT, c.lpszClassName, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, parent, nullptr, c.hInstance, nullptr);
}
