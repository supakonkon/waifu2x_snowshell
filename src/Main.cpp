#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <cwchar>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include "Upscale.h"

namespace {
enum { ID_LIST = 100, ID_ALGORITHM, ID_NOISE, ID_TTA, ID_BY_SCALE, ID_SCALE, ID_BY_EDGE, ID_EDGE, ID_FORMAT, ID_START, ID_STOP, ID_CLEAR, ID_PROGRESS, ID_STATUS, ID_GPU, ID_DEVICE, ID_BY_SHORT, ID_SHORT };
const UINT WM_ITEM = WM_APP + 1, WM_FINISHED = WM_APP + 2, WM_THUMBNAIL = WM_APP + 3, WM_GPUS = WM_APP + 4, WM_DEVICE = WM_APP + 5, WM_NOISES = WM_APP + 6;
const int Edge = 150, CellW = 176, CellH = 200;   // 96dpiでの縮小画像とマスの大きさ

struct Item { Job job; Size size; std::wstring output, status, detail; bool finished = false, failed = false, slow = false; unsigned id = 0; HBITMAP picture = nullptr; Size pictureSize; };
struct Update { size_t index; std::wstring text; bool finished, failed; std::wstring detail; bool slow; };   // slowはGPUのはずがCPUになったもの
struct Picture { unsigned id; std::vector<BYTE> pixels; Size size; };

HWND window;
HFONT font;
int dpi = 96;
std::vector<Item> items;
std::thread worker, painter, prober;
std::vector<std::pair<unsigned, std::wstring>> wanted;   // 縮小画像を待つ一覧。lockで守る
std::mutex lock;
std::condition_variable wake;
bool quitting = false;
unsigned nextId = 0;
std::wstring badReason;   // 最後に読めなかった画像とその理由
std::vector<Gpu> gpus;
std::wstring savedGpu;
std::atomic<bool> cancel{false};
bool running = false, closing = false, probed = false;
bool warnDevice = false;   // 装置の行を目立たせる
std::atomic<unsigned> doneOnCpu{0};
std::wstring ini;
HWND algorithmTip;   // アルゴリズムの強みと弱み
int tipShown = -1;
int noisesFor = -1;   // ノイズ除去の選択肢がどのアルゴリズムのものか

HWND Get(int id) { return GetDlgItem(window, id); }
int Px(int v) { return MulDiv(v, dpi, 96); }
int Selected(int id) { return (int)SendMessageW(Get(id), CB_GETCURSEL, 0, 0); }
bool Checked(int id) { return SendMessageW(Get(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
void Check(int id, bool on) { SendMessageW(Get(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
std::wstring Text(int id) { wchar_t s[64] = {}; GetWindowTextW(Get(id), s, 64); return s; }
void Status(const std::wstring& s) { SetWindowTextW(Get(ID_STATUS), s.c_str()); }
void ShowDevice(const std::wstring& s, bool warn) {
    warnDevice = warn;
    SetWindowTextW(Get(ID_DEVICE), s.c_str());
    InvalidateRect(Get(ID_DEVICE), nullptr, TRUE);
}
std::wstring Describe(Size s) { return std::to_wstring(s.w) + L" × " + std::to_wstring(s.h); }

HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

// 開始前に、どの装置で処理するかを示す
void PreviewDevice() {
    const int i = Selected(ID_GPU);   // 自動、GPU…、CPUの順
    const Gpu* gpu = i <= 0 ? PickGpu(gpus) : i <= (int)gpus.size() ? &gpus[i - 1] : nullptr;
    if (i > (int)gpus.size()) ShowDevice(L"CPUで処理します（とても遅い。TTAは使えません）", false);
    else if (!probed) ShowDevice(L"使えるGPUを調べています…", false);
    else if (gpu) ShowDevice(gpu->name + L" で処理します（失敗したらCPUに切り替え）", false);
    else ShowDevice(L"使えるGPUが見つからないため、CPUで処理します（とても遅い。TTAは使えません）", true);
}

bool ReadTarget(Target& t) {
    t.by = Checked(ID_BY_EDGE) ? ByLongEdge : Checked(ID_BY_SHORT) ? ByShortEdge : ByScale;
    const std::wstring s = Text(t.by == ByLongEdge ? ID_EDGE : t.by == ByShortEdge ? ID_SHORT : ID_SCALE);
    wchar_t* end = nullptr;
    t.value = wcstod(s.c_str(), &end);
    if (end == s.c_str() || *end) return false;
    return t.by == ByScale ? t.value >= 1 && t.value <= 16 : t.value >= 1 && t.value <= 65535 && t.value == std::floor(t.value);
}

void Redraw(size_t i) { ListView_RedrawItems(Get(ID_LIST), (int)i, (int)i); }

void RefreshSizes() {
    Target t;
    const bool ok = ReadTarget(t);
    for (size_t i = 0; i < items.size(); ++i) {
        std::wstring s;
        if (ok) {
            const Size out = TargetSize(items[i].size, t);
            s = out.w < items[i].size.w || out.h < items[i].size.h ? L"元の方が大きい" : Describe(out);
        }
        items[i].output = s;
    }
    InvalidateRect(Get(ID_LIST), nullptr, FALSE);
}

void RefreshControls() {
    for (int id : {ID_ALGORITHM, ID_NOISE, ID_TTA, ID_BY_SCALE, ID_BY_EDGE, ID_BY_SHORT, ID_FORMAT, ID_GPU}) EnableWindow(Get(id), !running);
    EnableWindow(Get(ID_SCALE), !running && Checked(ID_BY_SCALE));
    EnableWindow(Get(ID_EDGE), !running && Checked(ID_BY_EDGE));
    EnableWindow(Get(ID_SHORT), !running && Checked(ID_BY_SHORT));
    EnableWindow(Get(ID_START), !running && !items.empty());
    EnableWindow(Get(ID_CLEAR), !running && !items.empty());
    EnableWindow(Get(ID_STOP), running && !cancel);
}

void FillNoise(int level) {
    const Algorithm& a = Algorithms()[noisesFor = Selected(ID_ALGORITHM)];
    HWND h = Get(ID_NOISE);
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    int choice = a.defaultNoise;
    for (size_t i = 0; i < a.noises.size(); ++i) {
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)a.noises[i].label);
        if (a.noises[i].level == level) choice = (int)i;
    }
    SendMessageW(h, CB_SETCURSEL, choice, 0);
}

void HideTip() {
    if (tipShown < 0) return;
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    SendMessageW(algorithmTip, TTM_TRACKACTIVATE, FALSE, (LPARAM)&tool);
    tipShown = -1;
}

// アルゴリズムの強みと弱みを、開いた一覧に重ならないようコンボボックスの右（入らなければ左）に出す
void ShowTip(int algorithm) {
    if (algorithm == tipShown || algorithm < 0 || algorithm >= (int)Algorithms().size()) return;
    const Algorithm& a = Algorithms()[algorithm];
    std::wstring text = std::wstring(a.label) + L"\n強み：" + a.pros + L"\n弱み：" + a.cons;
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    tool.lpszText = &text[0];
    SendMessageW(algorithmTip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
    const LRESULT size = SendMessageW(algorithmTip, TTM_GETBUBBLESIZE, 0, (LPARAM)&tool);
    RECT box;
    GetWindowRect(Get(ID_ALGORITHM), &box);
    MONITORINFO screen = {};
    screen.cbSize = sizeof(screen);
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &screen);
    int x = box.right + Px(6), y = box.top;
    if (x + LOWORD(size) > screen.rcWork.right) x = std::max((int)screen.rcWork.left, (int)box.left - Px(6) - LOWORD(size));
    y = std::max((int)screen.rcWork.top, std::min(y, (int)screen.rcWork.bottom - HIWORD(size)));
    SendMessageW(algorithmTip, TTM_TRACKPOSITION, 0, MAKELPARAM(x, y));
    SendMessageW(algorithmTip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&tool);
    tipShown = algorithm;
}

// 閉じたコンボボックス（which=0）と、開いた一覧（which=1）の上のマウスを見る
LRESULT CALLBACK WatchMouse(HWND h, UINT message, WPARAM wp, LPARAM lp, UINT_PTR which, DWORD_PTR) {
    if (message == WM_MOUSEMOVE && which) {
        const DWORD item = (DWORD)SendMessageW(h, LB_ITEMFROMPOINT, 0, lp);
        if (!HIWORD(item)) ShowTip(LOWORD(item));
    } else if (message == WM_MOUSEMOVE && !SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0)) {
        ShowTip(Selected(ID_ALGORITHM));
        TRACKMOUSEEVENT leave = {sizeof(leave), TME_LEAVE, h, 0};
        TrackMouseEvent(&leave);
    } else if (message == WM_MOUSELEAVE && !which && !SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0)) HideTip();
    return DefSubclassProc(h, message, wp, lp);
}

void CreateTip() {
    algorithmTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, window, nullptr, GetModuleHandleW(nullptr), nullptr);
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    tool.hwnd = window;
    wchar_t empty[] = L"";
    tool.lpszText = empty;
    SendMessageW(algorithmTip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
    SendMessageW(algorithmTip, TTM_SETMAXTIPWIDTH, 0, Px(300));
    SendMessageW(algorithmTip, WM_SETFONT, (WPARAM)font, FALSE);
    COMBOBOXINFO combo = {};
    combo.cbSize = sizeof(combo);
    SetWindowSubclass(Get(ID_ALGORITHM), WatchMouse, 0, 0);
    if (GetComboBoxInfo(Get(ID_ALGORITHM), &combo)) SetWindowSubclass(combo.hwndList, WatchMouse, 1, 0);
}

int NoiseLevel() { return Algorithms()[Selected(ID_ALGORITHM)].noises[Selected(ID_NOISE)].level; }

void ClearItems() {
    { std::lock_guard<std::mutex> hold(lock); wanted.clear(); }
    for (Item& i : items) if (i.picture) DeleteObject(i.picture);
    items.clear();
    ListView_DeleteAllItems(Get(ID_LIST));
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, 0, 0);
}

bool IsImage(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    for (const wchar_t* e : {L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".webp", L".avif", L".bmp", L".tif", L".tiff", L".gif"})
        if (!_wcsicmp(name.c_str() + dot, e)) return true;
    return false;
}

void AddFile(const std::wstring& path, const std::wstring& folder, unsigned& bad) {
    for (const Item& i : items) if (!_wcsicmp(i.job.input.c_str(), path.c_str())) return;
    Item item;
    item.job = {path, folder};
    try { item.size = ReadSize(path); }
    catch (const ImageError& e) { ++bad; badReason = path.substr(path.find_last_of(L'\\') + 1) + L"：" + e.message; return; }
    catch (const std::exception&) { ++bad; badReason = L"メモリが足りません"; return; }
    item.id = ++nextId;
    item.status = L"待機";
    items.push_back(item);
    LVITEMW row = {};
    row.mask = LVIF_IMAGE;
    row.iItem = (int)items.size() - 1;
    ListView_InsertItem(Get(ID_LIST), &row);
    { std::lock_guard<std::mutex> hold(lock); wanted.push_back({item.id, path}); }
    wake.notify_one();
}

// フォルダーは構造を保って「<名前>_upscaled」に出力する。
void AddFolder(const std::wstring& path, const std::wstring& output, unsigned& bad) {
    WIN32_FIND_DATAW d;
    HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &d);
    if (find == INVALID_HANDLE_VALUE) { ++bad; return; }
    do {
        const std::wstring name = d.cFileName;
        if (name == L"." || name == L".." || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) AddFolder(path + L"\\" + name, output + L"\\" + name, bad);
        else if (IsImage(name)) AddFile(path + L"\\" + name, output, bad);
    } while (FindNextFileW(find, &d));
    FindClose(find);
}

void AddPaths(const std::vector<std::wstring>& paths) {
    if (running) { Status(L"処理中は追加できません"); return; }
    if (paths.empty()) return;
    bool allFinished = !items.empty();
    for (const Item& i : items) allFinished = allFinished && i.finished;
    if (allFinished) ClearItems();   // 前回分が終わっていれば入れ替える
    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    unsigned bad = 0;
    badReason.clear();
    for (std::wstring p : paths) {
        std::vector<wchar_t> full(32768);
        if (GetFullPathNameW(p.c_str(), (DWORD)full.size(), full.data(), nullptr)) p = full.data();
        while (p.size() > 3 && p.back() == L'\\') p.pop_back();
        const DWORD attributes = GetFileAttributesW(p.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) ++bad;
        else if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) AddFile(p, L"", bad);
        else if (p.size() <= 3) ++bad;   // ドライブ全体は対象にしない
        else AddFolder(p, p + L"_upscaled", bad);
    }
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    RefreshSizes();
    RefreshControls();
    Status(std::to_wstring(items.size()) + L" 枚" + (bad ? L"（読めないもの " + std::to_wstring(bad) + L" 件は除外）" + badReason : L""));
}

void Post(size_t index, const std::wstring& text, bool finished, bool failed = false, const std::wstring& detail = L"", bool slow = false) {
    auto* u = new Update{index, text, finished, failed, detail, slow};
    if (!PostMessageW(window, WM_ITEM, 0, (LPARAM)u)) delete u;
}

void Start() {
    Settings s;
    s.algorithm = (size_t)Selected(ID_ALGORITHM);
    s.noise = NoiseLevel();
    s.tta = Checked(ID_TTA);
    s.format = (Format)Selected(ID_FORMAT);
    const int device = Selected(ID_GPU);   // 自動、GPU…、CPUの順
    s.gpu = device <= 0 ? L"" : device <= (int)gpus.size() ? gpus[device - 1].id : L"-1";
    if (device > 0 && device <= (int)gpus.size()) s.gpuName = gpus[device - 1].name;
    if (!ReadTarget(s.target)) {
        MessageBoxW(window, L"倍率は1～16、長辺と短辺は1～65535の整数で指定してください。", L"Snowshell Lite", MB_ICONINFORMATION);
        return;
    }
    for (bool cpu : {false, true}) {   // 途中でCPUに切り替わることもあるので両方要る
        const std::wstring exe = EnginePath(Algorithms()[s.algorithm], cpu);
        if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MessageBoxW(window, (L"エンジンが見つかりません。\n" + exe).c_str(), L"Snowshell Lite", MB_ICONERROR);
        return;
    }
    std::vector<Job> jobs;
    for (size_t i = 0; i < items.size(); ++i) {
        items[i].finished = items[i].failed = items[i].slow = false;
        items[i].detail.clear();
        items[i].status = L"待機";
        jobs.push_back(items[i].job);
    }
    InvalidateRect(Get(ID_LIST), nullptr, FALSE);
    cancel = false;
    doneOnCpu = 0;
    running = true;
    SendMessageW(Get(ID_PROGRESS), PBM_SETRANGE32, 0, (LPARAM)jobs.size());
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, 0, 0);
    Status(L"処理中");
    RefreshControls();
    worker = std::thread([jobs, s] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        unsigned done = 0, failed = 0;
        Batch batch;
        batch.device = [](const std::wstring& name, bool warn) {
            auto* text = new std::wstring(name);
            if (!PostMessageW(window, WM_DEVICE, warn, (LPARAM)text)) delete text;
        };
        for (size_t i = 0; i < jobs.size() && !cancel; ++i) {
            try {
                std::wstring last;
                const Result r = Upscale(jobs[i], s, cancel, batch, [&](const std::wstring& t) {
                    if (t != last) Post(i, last = t, false);
                });
                ++done;
                doneOnCpu += r.cpu;
                const std::wstring kind = r.saved.empty() ? L"" : L" " + r.saved.substr(0, r.saved.find(L'（'));
                Post(i, (r.cpu ? L"完了（CPU）" : L"完了（GPU）") + kind, true, false, (r.saved.empty() ? L"" : r.saved + L"\n") + r.device + (r.note.empty() ? L"" : L"\n" + r.note), r.cpu && s.gpu != L"-1");
            } catch (const Cancelled&) {
                Post(i, L"中止", false);
            } catch (const ImageError& e) {
                ++failed;
                Post(i, L"失敗：" + e.message, true, true);
            } catch (const std::exception&) {
                ++failed;
                Post(i, L"失敗：メモリ不足などの内部エラー", true, true);
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
        PostMessageW(window, WM_FINISHED, done, failed);
    });
}

// 縮小画像を裏で順に作る。
void PaintLoop() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        std::pair<unsigned, std::wstring> next;
        {
            std::unique_lock<std::mutex> hold(lock);
            wake.wait(hold, [] { return quitting || !wanted.empty(); });
            if (quitting) break;
            next = wanted.front();
            wanted.erase(wanted.begin());
        }
        try {
            auto picture = std::make_unique<Picture>();
            picture->id = next.first;
            picture->pixels = Thumbnail(next.second, (unsigned)Px(Edge), picture->size);
            if (PostMessageW(window, WM_THUMBNAIL, 0, (LPARAM)picture.get())) picture.release();
        } catch (const ImageError&) {
        } catch (const std::exception&) {
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

void FillGpus() {
    HWND h = Get(ID_GPU);
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)L"自動");
    for (const Gpu& g : gpus) SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)g.name.c_str());
    SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)L"CPU（とても遅い）");
    int choice = savedGpu == L"CPU" ? (int)gpus.size() + 1 : 0;
    for (size_t i = 0; i < gpus.size(); ++i) if (gpus[i].name == savedGpu) choice = (int)i + 1;
    SendMessageW(h, CB_SETCURSEL, choice, 0);
}

LRESULT DrawItem(NMLVCUSTOMDRAW* d) {
    if (d->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (d->nmcd.dwDrawStage != CDDS_ITEMPREPAINT || d->nmcd.dwItemSpec >= items.size()) return CDRF_DODEFAULT;
    const Item& item = items[d->nmcd.dwItemSpec];
    HWND list = Get(ID_LIST);
    HDC dc = d->nmcd.hdc;
    RECT r;
    ListView_GetItemRect(list, (int)d->nmcd.dwItemSpec, &r, LVIR_ICON);
    const bool selected = ListView_GetItemState(list, (int)d->nmcd.dwItemSpec, LVIS_SELECTED) != 0;
    HBRUSH back = CreateSolidBrush(selected ? RGB(204, 228, 247) : RGB(255, 255, 255));
    FillRect(dc, &r, back);
    DeleteObject(back);
    const int middle = (r.left + r.right) / 2, box = Px(Edge);
    if (item.picture) {
        HDC memory = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(memory, item.picture);
        BitBlt(dc, middle - (int)item.pictureSize.w / 2, r.top + Px(4) + (box - (int)item.pictureSize.h) / 2, (int)item.pictureSize.w, (int)item.pictureSize.h, memory, 0, 0, SRCCOPY);
        SelectObject(memory, old);
        DeleteDC(memory);
    }
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    RECT line = {r.left + Px(2), r.top + box + Px(8), r.right - Px(2), r.top + box + Px(26)};
    const DWORD style = DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
    SetTextColor(dc, RGB(32, 32, 32));
    DrawTextW(dc, (item.output.empty() ? Describe(item.size) : L"→ " + item.output).c_str(), -1, &line, style);
    OffsetRect(&line, 0, Px(18));
    SetTextColor(dc, item.failed ? RGB(192, 32, 32) : item.slow ? RGB(176, 88, 0) : item.finished ? RGB(16, 124, 16) : item.status == L"待機" ? RGB(120, 120, 120) : RGB(0, 95, 184));
    DrawTextW(dc, item.status.c_str(), -1, &line, style);
    SelectObject(dc, oldFont);
    return CDRF_SKIPDEFAULT;
}

void Load() {
    auto number = [](const wchar_t* key, int fallback) { return (int)GetPrivateProfileIntW(L"settings", key, fallback, ini.c_str()); };
    auto text = [](const wchar_t* key, const wchar_t* fallback) {
        wchar_t s[32];
        GetPrivateProfileStringW(L"settings", key, fallback, s, 32, ini.c_str());
        return std::wstring(s);
    };
    const int algorithm = number(L"algorithm", 0);
    SendMessageW(Get(ID_ALGORITHM), CB_SETCURSEL, algorithm >= 0 && algorithm < (int)Algorithms().size() ? algorithm : 0, 0);
    FillNoise(number(L"noise", 0));
    Check(ID_TTA, number(L"tta", 0) != 0);
    const int by = number(L"long_edge", 0);   // 名前は、倍率か長辺かの2択だったころのもの
    Check(by == ByShortEdge ? ID_BY_SHORT : by ? ID_BY_EDGE : ID_BY_SCALE, true);
    SetWindowTextW(Get(ID_SCALE), text(L"scale", L"2").c_str());
    SetWindowTextW(Get(ID_EDGE), text(L"edge", L"3840").c_str());
    SetWindowTextW(Get(ID_SHORT), text(L"short", L"2160").c_str());
    SendMessageW(Get(ID_FORMAT), CB_SETCURSEL, std::min(4u, (unsigned)number(L"format", 0)), 0);
    wchar_t gpu[256];
    GetPrivateProfileStringW(L"settings", L"gpu", L"", gpu, 256, ini.c_str());
    savedGpu = gpu;
    FillGpus();
}

void SaveSettings() {
    auto put = [](const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(L"settings", key, v.c_str(), ini.c_str()); };
    put(L"algorithm", std::to_wstring(Selected(ID_ALGORITHM)));
    put(L"noise", std::to_wstring(NoiseLevel()));
    put(L"tta", Checked(ID_TTA) ? L"1" : L"0");
    put(L"long_edge", std::to_wstring(Checked(ID_BY_SHORT) ? ByShortEdge : Checked(ID_BY_EDGE) ? ByLongEdge : ByScale));
    put(L"scale", Text(ID_SCALE));
    put(L"edge", Text(ID_EDGE));
    put(L"short", Text(ID_SHORT));
    put(L"format", std::to_wstring(Selected(ID_FORMAT)));
    put(L"gpu", savedGpu);
}

void Create() {
    HWND list = Add(WC_LISTVIEWW, L"", LVS_ICON | LVS_AUTOARRANGE | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(list, LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
    // マスの大きさだけを決める空の画像。中身はDrawItemで描く。
    HIMAGELIST cells = ImageList_Create(Px(CellW), Px(CellH), ILC_COLOR32, 1, 0);
    HDC dc = GetDC(window);
    HBITMAP blank = CreateCompatibleBitmap(dc, Px(CellW), Px(CellH));
    ReleaseDC(window, dc);
    ImageList_Add(cells, blank, nullptr);
    DeleteObject(blank);
    ListView_SetImageList(list, cells, LVSIL_NORMAL);
    ListView_SetIconSpacing(list, Px(CellW + 8), Px(CellH + 8));
    const DWORD drop = CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL;
    Add(L"STATIC", L"アルゴリズム", SS_CENTERIMAGE, 201);
    Add(L"COMBOBOX", L"", drop, ID_ALGORITHM);
    for (const Algorithm& a : Algorithms()) SendMessageW(Get(ID_ALGORITHM), CB_ADDSTRING, 0, (LPARAM)a.label);
    Add(L"STATIC", L"ノイズ除去", SS_CENTERIMAGE, 202);
    Add(L"COMBOBOX", L"", drop, ID_NOISE);
    Add(L"STATIC", L"大きさ", SS_CENTERIMAGE, 203);
    Add(L"BUTTON", L"倍率", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, ID_BY_SCALE);
    Add(L"BUTTON", L"長辺", BS_AUTORADIOBUTTON, ID_BY_EDGE);
    Add(L"BUTTON", L"短辺", BS_AUTORADIOBUTTON, ID_BY_SHORT);
    Add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_GROUP, ID_SCALE);
    for (const wchar_t* s : {L"1.5", L"2", L"3", L"4"}) SendMessageW(Get(ID_SCALE), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"STATIC", L"倍", SS_CENTERIMAGE, 204);
    Add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP, ID_EDGE);
    for (const wchar_t* s : {L"1920", L"2560", L"3840", L"4096", L"7680"}) SendMessageW(Get(ID_EDGE), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"STATIC", L"px", SS_CENTERIMAGE, 205);
    Add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP, ID_SHORT);
    for (const wchar_t* s : {L"1080", L"1440", L"2160", L"2880", L"4320"}) SendMessageW(Get(ID_SHORT), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"STATIC", L"px", SS_CENTERIMAGE, 208);
    Add(L"STATIC", L"保存形式", SS_CENTERIMAGE, 206);
    Add(L"COMBOBOX", L"", drop, ID_FORMAT);
    for (const wchar_t* s : {L"PNG", L"WebP（可逆）", L"JPEG（品質95）", L"AVIF（4:4:4・高画質）", L"AVIFとWebPの小さい方"}) SendMessageW(Get(ID_FORMAT), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"STATIC", L"処理装置", SS_CENTERIMAGE, 207);
    Add(L"COMBOBOX", L"", drop, ID_GPU);
    Add(L"BUTTON", L"高品質（TTA・約8倍の時間）", BS_AUTOCHECKBOX | WS_TABSTOP, ID_TTA);
    Add(L"BUTTON", L"拡大開始", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_START);
    Add(L"BUTTON", L"中止", WS_TABSTOP, ID_STOP);
    Add(L"BUTTON", L"一覧を空にする", WS_TABSTOP, ID_CLEAR);
    Add(PROGRESS_CLASSW, L"", 0, ID_PROGRESS);
    Add(L"STATIC", L"画像かフォルダーをドロップしてください", SS_CENTERIMAGE | SS_ENDELLIPSIS, ID_STATUS);
    Add(L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, ID_DEVICE);
    CreateTip();
    Load();
    PreviewDevice();
    RefreshControls();
    DragAcceptFiles(window, TRUE);
    painter = std::thread(PaintLoop);
    prober = std::thread([] {
        auto* found = new std::vector<Gpu>(ListGpus());
        if (!PostMessageW(window, WM_GPUS, 0, (LPARAM)found)) delete found;
    });
}

void Layout() {
    RECT r;
    GetClientRect(window, &r);
    const int w = MulDiv(r.right, 96, dpi), h = MulDiv(r.bottom, 96, dpi), top = h - 216;
    auto place = [](int id, int x, int y, int cx, int cy) { MoveWindow(Get(id), Px(x), Px(y), Px(cx), Px(cy), TRUE); };
    place(ID_LIST, 12, 12, w - 24, top - 22);
    place(201, 12, top, 90, 26);       place(ID_ALGORITHM, 104, top, 270, 300);
    place(202, 392, top, 74, 26);      place(ID_NOISE, 468, top, 170, 300);
    place(203, 12, top + 36, 90, 26);  place(ID_BY_SCALE, 104, top + 36, 56, 26);
    place(ID_SCALE, 162, top + 36, 70, 300);   place(204, 238, top + 36, 24, 26);
    place(ID_BY_EDGE, 278, top + 36, 56, 26);  place(ID_EDGE, 336, top + 36, 84, 300);
    place(205, 426, top + 36, 24, 26);
    place(ID_BY_SHORT, 466, top + 36, 56, 26); place(ID_SHORT, 524, top + 36, 84, 300);
    place(208, 614, top + 36, 24, 26);
    place(206, 12, top + 72, 90, 26);  place(ID_FORMAT, 104, top + 72, 168, 300);
    place(207, 278, top + 72, 74, 26);  place(ID_GPU, 354, top + 72, 284, 300);
    place(ID_TTA, 104, top + 111, 230, 26);
    place(ID_CLEAR, w - 372, top + 108, 120, 32);
    place(ID_STOP, w - 244, top + 108, 90, 32);
    place(ID_START, w - 146, top + 108, 134, 32);
    place(ID_PROGRESS, 12, top + 150, w - 24, 8);
    place(ID_STATUS, 12, top + 162, w - 24, 24);
    place(ID_DEVICE, 12, top + 184, w - 24, 24);
}

LRESULT CALLBACK Procedure(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_CREATE:
        window = h;
        Create();
        return 0;
    case WM_SIZE:
        HideTip();
        Layout();
        return 0;
    case WM_MOVE:
        HideTip();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) HideTip();
        break;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)lp)->ptMinTrackSize = {Px(740), Px(502)};
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        if (warnDevice && (HWND)lp == Get(ID_DEVICE)) SetTextColor((HDC)wp, RGB(176, 88, 0));
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        std::vector<std::wstring> paths;
        for (UINT i = 0, n = DragQueryFileW(d, 0xffffffff, nullptr, 0); i < n; ++i) {
            std::wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0);
            s.resize(DragQueryFileW(d, i, &s[0], (UINT)s.size()));
            paths.push_back(s);
        }
        DragFinish(d);
        AddPaths(paths);
        SetForegroundWindow(h);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_ALGORITHM:
            if (HIWORD(wp) == CBN_SELCHANGE) FillNoise(-99);
            if (HIWORD(wp) == CBN_SELCHANGE || HIWORD(wp) == CBN_DROPDOWN) ShowTip(Selected(ID_ALGORITHM));   // キーボードで選ぶときも出す
            if (HIWORD(wp) == CBN_CLOSEUP || HIWORD(wp) == CBN_KILLFOCUS) HideTip();
            // Escなどで一覧を閉じると、選択が変わってもCBN_SELCHANGEが来ないことがある
            if (HIWORD(wp) == CBN_CLOSEUP) PostMessageW(h, WM_NOISES, 0, 0);
            break;
        case ID_GPU:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                const int i = Selected(ID_GPU);
                savedGpu = i <= 0 ? L"" : i <= (int)gpus.size() ? gpus[i - 1].name : L"CPU";
                PreviewDevice();
            }
            break;
        case ID_BY_SCALE: case ID_BY_EDGE: case ID_BY_SHORT:
            RefreshControls(); RefreshSizes();
            break;
        case ID_SCALE: case ID_EDGE: case ID_SHORT:
            if (HIWORD(wp) == CBN_EDITCHANGE) RefreshSizes();
            // 選択直後はまだ文字列が変わっていないので、後で更新する
            else if (HIWORD(wp) == CBN_SELCHANGE) PostMessageW(h, WM_COMMAND, MAKEWPARAM(LOWORD(wp), CBN_EDITCHANGE), lp);
            break;
        case ID_START: if (!running && !items.empty()) Start(); break;
        case ID_STOP: case IDCANCEL:
            if (running && !cancel) { cancel = true; Status(L"中止しています"); RefreshControls(); }
            break;
        case ID_CLEAR: if (!running) { ClearItems(); RefreshControls(); Status(L"画像かフォルダーをドロップしてください"); } break;
        }
        return 0;
    case WM_NOTIFY: {
        auto* n = (NMHDR*)lp;
        if (n->idFrom == ID_LIST && n->code == NM_CUSTOMDRAW) return DrawItem((NMLVCUSTOMDRAW*)lp);
        if (n->idFrom == ID_LIST && n->code == LVN_GETINFOTIPW) {
            auto* tip = (NMLVGETINFOTIPW*)lp;
            if (tip->iItem >= 0 && (size_t)tip->iItem < items.size()) {
                const Item& i = items[tip->iItem];
                const std::wstring text = i.job.input.substr(i.job.input.find_last_of(L'\\') + 1) + L"\n" + Describe(i.size) + L"\n" + i.status + (i.detail.empty() ? L"" : L"\n" + i.detail);
                lstrcpynW(tip->pszText, text.c_str(), tip->cchTextMax);
            }
            return 0;
        }
        if (n->idFrom == ID_LIST && n->code == LVN_KEYDOWN && ((NMLVKEYDOWN*)lp)->wVKey == VK_DELETE && !running) {
            for (int i = (int)items.size() - 1; i >= 0; --i)
                if (ListView_GetItemState(n->hwndFrom, i, LVIS_SELECTED)) {
                    if (items[i].picture) DeleteObject(items[i].picture);
                    items.erase(items.begin() + i);
                    ListView_DeleteItem(n->hwndFrom, i);
                }
            RefreshControls();
        }
        return 0;
    }
    case WM_ITEM: {
        std::unique_ptr<Update> u((Update*)lp);
        items[u->index].status = u->text;
        items[u->index].failed = u->failed;
        items[u->index].detail = u->detail;
        items[u->index].slow = u->slow;
        if (u->failed) Status(u->text);
        if (u->finished) {
            items[u->index].finished = true;
            SendMessageW(Get(ID_PROGRESS), PBM_DELTAPOS, 1, 0);
        }
        Redraw(u->index);
        return 0;
    }
    case WM_THUMBNAIL: {
        std::unique_ptr<Picture> p((Picture*)lp);
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].id != p->id) continue;
            BITMAPINFO info = {};
            info.bmiHeader.biSize = sizeof(info.bmiHeader);
            info.bmiHeader.biWidth = (LONG)p->size.w;
            info.bmiHeader.biHeight = -(LONG)p->size.h;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            items[i].picture = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (items[i].picture) memcpy(bits, p->pixels.data(), p->pixels.size());
            items[i].pictureSize = p->size;
            Redraw(i);
        }
        return 0;
    }
    case WM_GPUS: {
        std::unique_ptr<std::vector<Gpu>> found((std::vector<Gpu>*)lp);
        gpus = *found;
        probed = true;
        FillGpus();
        if (!running) PreviewDevice();
        return 0;
    }
    case WM_DEVICE: {
        std::unique_ptr<std::wstring> text((std::wstring*)lp);
        ShowDevice(L"処理装置：" + *text, wp != 0);
        return 0;
    }
    case WM_NOISES:
        if (Selected(ID_ALGORITHM) != noisesFor) FillNoise(-99);
        return 0;
    case WM_FINISHED:
        worker.join();
        running = false;
        if (closing) { DestroyWindow(h); return 0; }
        Status((cancel ? L"中止：成功 " : L"終了：成功 ") + std::to_wstring(wp) + L" 枚" + (doneOnCpu ? L"（うちCPU " + std::to_wstring(doneOnCpu) + L" 枚）" : L"") + L"、失敗 " + std::to_wstring(lp) + L" 枚");
        RefreshControls();
        FlashWindow(h, TRUE);
        return 0;
    case WM_CLOSE:
        if (running) { closing = true; cancel = true; Status(L"中止して終了します"); RefreshControls(); return 0; }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        SaveSettings();
        { std::lock_guard<std::mutex> hold(lock); quitting = true; }
        wake.notify_all();
        painter.join();
        prober.join();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, message, wp, lp);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    HDC dc = GetDC(nullptr);
    dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    font = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Yu Gothic UI");
    ini = AppFolder() + L"\\snowshell-lite.ini";
    WNDCLASSW c = {};
    c.lpfnWndProc = Procedure;
    c.hInstance = instance;
    c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    c.lpszClassName = L"SnowshellLite";
    RegisterClassW(&c);
    HWND h = CreateWindowExW(0, c.lpszClassName, L"Snowshell Lite", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        Px(820), Px(702), nullptr, nullptr, instance, nullptr);
    if (!h) return 1;
    ShowWindow(h, show);

    int count = 0;   // exeのアイコンへ落とされた画像も受け取る
    if (LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count)) {
        if (count > 1) AddPaths(std::vector<std::wstring>(args + 1, args + count));
        LocalFree(args);
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(h, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    CoUninitialize();
    return 0;
}
