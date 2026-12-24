#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <cwchar>
#include <memory>
#include <thread>
#include "Upscale.h"

namespace {
enum { ID_LIST = 100, ID_ALGORITHM, ID_NOISE, ID_TTA, ID_BY_SCALE, ID_SCALE, ID_BY_EDGE, ID_EDGE, ID_FORMAT, ID_START, ID_STOP, ID_CLEAR, ID_PROGRESS, ID_STATUS };
const UINT WM_ITEM = WM_APP + 1, WM_FINISHED = WM_APP + 2;

struct Item { Job job; Size size; std::wstring status; bool finished = false; };
struct Update { size_t index; std::wstring text; bool finished; };

HWND window;
HFONT font;
int dpi = 96;
std::vector<Item> items;
std::thread worker;
std::atomic<bool> cancel{false};
bool running = false, closing = false;
std::wstring ini;

HWND Get(int id) { return GetDlgItem(window, id); }
int Px(int v) { return MulDiv(v, dpi, 96); }
int Selected(int id) { return (int)SendMessageW(Get(id), CB_GETCURSEL, 0, 0); }
bool Checked(int id) { return SendMessageW(Get(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
void Check(int id, bool on) { SendMessageW(Get(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
std::wstring Text(int id) { wchar_t s[64] = {}; GetWindowTextW(Get(id), s, 64); return s; }
void Status(const std::wstring& s) { SetWindowTextW(Get(ID_STATUS), s.c_str()); }
std::wstring Describe(Size s) { return std::to_wstring(s.w) + L" × " + std::to_wstring(s.h); }

HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

bool ReadTarget(Target& t) {
    t.longEdge = Checked(ID_BY_EDGE);
    const std::wstring s = Text(t.longEdge ? ID_EDGE : ID_SCALE);
    wchar_t* end = nullptr;
    t.value = wcstod(s.c_str(), &end);
    if (end == s.c_str() || *end) return false;
    return t.longEdge ? t.value >= 1 && t.value <= 65535 && t.value == std::floor(t.value) : t.value >= 1 && t.value <= 16;
}

void SetCell(size_t row, int column, const std::wstring& s) {
    ListView_SetItemText(Get(ID_LIST), (int)row, column, const_cast<wchar_t*>(s.c_str()));
}

void RefreshSizes() {
    Target t;
    const bool ok = ReadTarget(t);
    for (size_t i = 0; i < items.size(); ++i) {
        std::wstring s = L"—";
        if (ok) {
            const Size out = TargetSize(items[i].size, t);
            s = out.w < items[i].size.w || out.h < items[i].size.h ? L"元画像の方が大きい" : Describe(out);
        }
        SetCell(i, 2, s);
    }
}

void RefreshControls() {
    for (int id : {ID_ALGORITHM, ID_NOISE, ID_TTA, ID_BY_SCALE, ID_BY_EDGE, ID_FORMAT}) EnableWindow(Get(id), !running);
    EnableWindow(Get(ID_SCALE), !running && Checked(ID_BY_SCALE));
    EnableWindow(Get(ID_EDGE), !running && Checked(ID_BY_EDGE));
    EnableWindow(Get(ID_START), !running && !items.empty());
    EnableWindow(Get(ID_CLEAR), !running && !items.empty());
    EnableWindow(Get(ID_STOP), running && !cancel);
}

void FillNoise(int level) {
    const Algorithm& a = Algorithms()[Selected(ID_ALGORITHM)];
    HWND h = Get(ID_NOISE);
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    int choice = a.defaultNoise;
    for (size_t i = 0; i < a.noises.size(); ++i) {
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)a.noises[i].label);
        if (a.noises[i].level == level) choice = (int)i;
    }
    SendMessageW(h, CB_SETCURSEL, choice, 0);
}

int NoiseLevel() { return Algorithms()[Selected(ID_ALGORITHM)].noises[Selected(ID_NOISE)].level; }

void ClearItems() {
    items.clear();
    ListView_DeleteAllItems(Get(ID_LIST));
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, 0, 0);
}

bool IsImage(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    for (const wchar_t* e : {L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".webp", L".bmp", L".tif", L".tiff", L".gif"})
        if (!_wcsicmp(name.c_str() + dot, e)) return true;
    return false;
}

void AddFile(const std::wstring& path, const std::wstring& folder, unsigned& bad) {
    for (const Item& i : items) if (!_wcsicmp(i.job.input.c_str(), path.c_str())) return;
    Item item;
    item.job = {path, folder};
    try { item.size = ReadSize(path); }
    catch (const ImageError&) { ++bad; return; }
    items.push_back(item);
    LVITEMW row = {};
    row.mask = LVIF_TEXT;
    row.iItem = (int)items.size() - 1;
    const std::wstring name = path.substr(path.find_last_of(L'\\') + 1);
    row.pszText = const_cast<wchar_t*>(name.c_str());
    ListView_InsertItem(Get(ID_LIST), &row);
    SetCell(items.size() - 1, 1, Describe(item.size));
    SetCell(items.size() - 1, 3, L"待機");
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
    Status(std::to_wstring(items.size()) + L" 枚" + (bad ? L"（読めないもの " + std::to_wstring(bad) + L" 件は除外）" : L""));
}

void Post(size_t index, const std::wstring& text, bool finished) {
    auto* u = new Update{index, text, finished};
    if (!PostMessageW(window, WM_ITEM, 0, (LPARAM)u)) delete u;
}

void Start() {
    Settings s;
    s.algorithm = (size_t)Selected(ID_ALGORITHM);
    s.noise = NoiseLevel();
    s.tta = Checked(ID_TTA);
    s.jpeg = Selected(ID_FORMAT) == 1;
    if (!ReadTarget(s.target)) {
        MessageBoxW(window, L"倍率は1～16、長辺は1～65535の整数で指定してください。", L"Snowshell Lite", MB_ICONINFORMATION);
        return;
    }
    const std::wstring exe = EnginePath(Algorithms()[s.algorithm]);
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(window, (L"エンジンが見つかりません。\n" + exe).c_str(), L"Snowshell Lite", MB_ICONERROR);
        return;
    }
    std::vector<Job> jobs;
    for (size_t i = 0; i < items.size(); ++i) {
        items[i].finished = false;
        SetCell(i, 3, L"待機");
        jobs.push_back(items[i].job);
    }
    cancel = false;
    running = true;
    SendMessageW(Get(ID_PROGRESS), PBM_SETRANGE32, 0, (LPARAM)jobs.size());
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, 0, 0);
    Status(L"処理中");
    RefreshControls();
    worker = std::thread([jobs, s] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        unsigned done = 0, failed = 0;
        for (size_t i = 0; i < jobs.size() && !cancel; ++i) {
            try {
                std::wstring last;
                const std::wstring saved = Upscale(jobs[i], s, cancel, [&](const std::wstring& t) {
                    if (t != last) Post(i, last = t, false);
                });
                ++done;
                Post(i, L"完了：" + saved.substr(saved.find_last_of(L'\\') + 1), true);
            } catch (const Cancelled&) {
                Post(i, L"中止", false);
            } catch (const ImageError& e) {
                ++failed;
                Post(i, L"失敗：" + e.message, true);
            } catch (const std::exception&) {
                ++failed;
                Post(i, L"失敗：メモリ不足などの内部エラー", true);
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
        PostMessageW(window, WM_FINISHED, done, failed);
    });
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
    Check(number(L"long_edge", 0) ? ID_BY_EDGE : ID_BY_SCALE, true);
    SetWindowTextW(Get(ID_SCALE), text(L"scale", L"2").c_str());
    SetWindowTextW(Get(ID_EDGE), text(L"edge", L"3840").c_str());
    SendMessageW(Get(ID_FORMAT), CB_SETCURSEL, number(L"jpeg", 0) ? 1 : 0, 0);
}

void SaveSettings() {
    auto put = [](const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(L"settings", key, v.c_str(), ini.c_str()); };
    put(L"algorithm", std::to_wstring(Selected(ID_ALGORITHM)));
    put(L"noise", std::to_wstring(NoiseLevel()));
    put(L"tta", Checked(ID_TTA) ? L"1" : L"0");
    put(L"long_edge", Checked(ID_BY_EDGE) ? L"1" : L"0");
    put(L"scale", Text(ID_SCALE));
    put(L"edge", Text(ID_EDGE));
    put(L"jpeg", Selected(ID_FORMAT) == 1 ? L"1" : L"0");
}

void Create() {
    DWORD extended = LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP;
    HWND list = Add(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP, ID_LIST, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(list, extended);
    const wchar_t* titles[] = {L"画像（ここへドラッグ＆ドロップ）", L"元のサイズ", L"出力サイズ", L"状態"};
    const int widths[] = {250, 110, 130, 260};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<wchar_t*>(titles[i]);
        c.cx = Px(widths[i]);
        ListView_InsertColumn(list, i, &c);
    }
    const DWORD drop = CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL;
    Add(L"STATIC", L"アルゴリズム", SS_CENTERIMAGE, 201);
    Add(L"COMBOBOX", L"", drop, ID_ALGORITHM);
    for (const Algorithm& a : Algorithms()) SendMessageW(Get(ID_ALGORITHM), CB_ADDSTRING, 0, (LPARAM)a.label);
    Add(L"STATIC", L"ノイズ除去", SS_CENTERIMAGE, 202);
    Add(L"COMBOBOX", L"", drop, ID_NOISE);
    Add(L"BUTTON", L"高品質（TTA・約8倍の時間）", BS_AUTOCHECKBOX | WS_TABSTOP, ID_TTA);
    Add(L"STATIC", L"大きさ", SS_CENTERIMAGE, 203);
    Add(L"BUTTON", L"倍率", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, ID_BY_SCALE);
    Add(L"BUTTON", L"長辺", BS_AUTORADIOBUTTON, ID_BY_EDGE);
    Add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_GROUP, ID_SCALE);
    for (const wchar_t* s : {L"1.5", L"2", L"3", L"4"}) SendMessageW(Get(ID_SCALE), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"STATIC", L"倍", SS_CENTERIMAGE, 204);
    Add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP, ID_EDGE);
    for (const wchar_t* s : {L"1920", L"2560", L"3840", L"4096", L"7680"}) SendMessageW(Get(ID_EDGE), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"STATIC", L"px", SS_CENTERIMAGE, 205);
    Add(L"STATIC", L"保存形式", SS_CENTERIMAGE, 206);
    Add(L"COMBOBOX", L"", drop, ID_FORMAT);
    for (const wchar_t* s : {L"PNG", L"JPEG（品質95）"}) SendMessageW(Get(ID_FORMAT), CB_ADDSTRING, 0, (LPARAM)s);
    Add(L"BUTTON", L"拡大開始", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_START);
    Add(L"BUTTON", L"中止", WS_TABSTOP, ID_STOP);
    Add(L"BUTTON", L"一覧を空にする", WS_TABSTOP, ID_CLEAR);
    Add(PROGRESS_CLASSW, L"", 0, ID_PROGRESS);
    Add(L"STATIC", L"画像かフォルダーをドロップしてください", SS_CENTERIMAGE | SS_ENDELLIPSIS, ID_STATUS);
    Load();
    RefreshControls();
    DragAcceptFiles(window, TRUE);
}

void Layout() {
    RECT r;
    GetClientRect(window, &r);
    const int w = MulDiv(r.right, 96, dpi), h = MulDiv(r.bottom, 96, dpi), top = h - 158;
    auto place = [](int id, int x, int y, int cx, int cy) { MoveWindow(Get(id), Px(x), Px(y), Px(cx), Px(cy), TRUE); };
    place(ID_LIST, 12, 12, w - 24, top - 22);
    place(201, 12, top, 90, 26);       place(ID_ALGORITHM, 104, top, 270, 300);
    place(202, 392, top, 74, 26);      place(ID_NOISE, 468, top, 170, 300);
    place(203, 12, top + 36, 90, 26);  place(ID_BY_SCALE, 104, top + 36, 56, 26);
    place(ID_SCALE, 162, top + 36, 70, 300);   place(204, 238, top + 36, 24, 26);
    place(ID_BY_EDGE, 278, top + 36, 56, 26);  place(ID_EDGE, 336, top + 36, 84, 300);
    place(205, 426, top + 36, 24, 26);         place(ID_TTA, 468, top + 36, 240, 26);
    place(206, 12, top + 72, 90, 26);  place(ID_FORMAT, 104, top + 72, 150, 300);
    place(ID_CLEAR, w - 372, top + 72, 120, 32);
    place(ID_STOP, w - 244, top + 72, 90, 32);
    place(ID_START, w - 146, top + 72, 134, 32);
    place(ID_PROGRESS, 12, top + 114, w - 24, 8);
    place(ID_STATUS, 12, top + 126, w - 24, 24);
}

LRESULT CALLBACK Procedure(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_CREATE:
        window = h;
        Create();
        return 0;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)lp)->ptMinTrackSize = {Px(740), Px(400)};
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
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
            break;
        case ID_BY_SCALE: case ID_BY_EDGE:
            RefreshControls(); RefreshSizes();
            break;
        case ID_SCALE: case ID_EDGE:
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
        if (n->idFrom == ID_LIST && n->code == LVN_KEYDOWN && ((NMLVKEYDOWN*)lp)->wVKey == VK_DELETE && !running) {
            for (int i = (int)items.size() - 1; i >= 0; --i)
                if (ListView_GetItemState(n->hwndFrom, i, LVIS_SELECTED)) { ListView_DeleteItem(n->hwndFrom, i); items.erase(items.begin() + i); }
            RefreshControls();
        }
        return 0;
    }
    case WM_ITEM: {
        std::unique_ptr<Update> u((Update*)lp);
        SetCell(u->index, 3, u->text);
        if (u->finished) {
            items[u->index].finished = true;
            SendMessageW(Get(ID_PROGRESS), PBM_DELTAPOS, 1, 0);
        }
        return 0;
    }
    case WM_FINISHED:
        worker.join();
        running = false;
        if (closing) { DestroyWindow(h); return 0; }
        Status((cancel ? L"中止：成功 " : L"終了：成功 ") + std::to_wstring(wp) + L" 枚、失敗 " + std::to_wstring(lp) + L" 枚");
        RefreshControls();
        FlashWindow(h, TRUE);
        return 0;
    case WM_CLOSE:
        if (running) { closing = true; cancel = true; Status(L"中止して終了します"); RefreshControls(); return 0; }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        SaveSettings();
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
        Px(820), Px(520), nullptr, nullptr, instance, nullptr);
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
