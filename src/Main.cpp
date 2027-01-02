#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <cwchar>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include "Audio.h"
#include "Inspect.h"
#include "Upscale.h"

namespace {
enum { ID_LIST = 100, ID_ALGORITHM, ID_NOISE, ID_TTA, ID_VALUE, ID_FORMAT, ID_START, ID_STOP, ID_CLEAR, ID_PROGRESS, ID_STATUS, ID_DEVICE, ID_COUNT, ID_PROS, ID_CONS, ID_UNIT, ID_NOISE_LABEL, ID_FORMAT_LABEL, ID_CONVERT_LABEL, ID_HINT, ID_PLACE_LABEL, ID_TAB, ID_CUTTER, ID_RUN_LABEL, ID_RUN_HINT, ID_COLOR, ID_FINISH_HINT, ID_USE_LABEL, ID_USE, ID_REPORT,
    ID_HEADING = 200, ID_LINE = 210, ID_BY = 220, ID_PLACE = 230, ID_CONVERT = 240, ID_RUN = 250, ID_FINISH = 260 };   // 見出し3つ、線3本、指定方法（ByScaleなどを足す）、保存先2つ（元画像と同じ、A:\\）、変換する場所2つ（このPC、NAS）、透過を実行する場所2つ（同じ）、透明な部分の仕上げ3つ（Finishを足す）
const UINT WM_ITEM = WM_APP + 1, WM_FINISHED = WM_APP + 2, WM_THUMBNAIL = WM_APP + 3, WM_GPUS = WM_APP + 4, WM_DEVICE = WM_APP + 5, WM_CHOSEN = WM_APP + 6, WM_NAS = WM_APP + 7, WM_INSPECTED = WM_APP + 8, WM_SELECTED = WM_APP + 9;
const int Panel = 336, TipWidth = 330;   // 設定欄の幅と、強みと弱みの説明の最大幅（96dpi）
const int Head = 40;   // いちばん上の「画像」「音源」の高さ（96dpi）
const int Top = 12;   // 見出しをタブに替えて増えた高さ
const int Edge = 150, CellW = 176, CellH = 200;   // 96dpiでの縮小画像とマスの大きさ

struct Item { Job job; Size size; std::wstring output, status, detail; bool scaled = false, finished = false, failed = false, slow = false; unsigned id = 0; HBITMAP picture = nullptr; Size pictureSize;
    size_t use = 0; std::shared_ptr<Inspection> inspection; std::wstring inspectError; };   // 解析の用途（Usesの添字）、結果、失敗の理由
struct Update { size_t index; std::wstring text; bool finished, failed; std::wstring detail; bool slow, scaled; std::wstring replace; };   // slowはGPUのはずがCPUになったもの。replaceは、一覧の画像と入れ替える拡大後の画像
struct Inspected { unsigned id; std::shared_ptr<Inspection> inspection; std::wstring error; };
struct Picture { unsigned id; std::vector<BYTE> pixels; Size size; };

const int SizeBys[] = {ByScale, ByLongEdge, ByShortEdge, ByMegapixel};
const COLORREF Gray = RGB(107, 107, 107), Orange = RGB(176, 88, 0);

HWND window;   // 画像のページ。画面全体（frame）の中に、音源のページと入れ替わりで出る
HWND frame, category, audioPage, focusInFrame;   // focusInFrameは、ほかのウィンドウに移る前にフォーカスがあった所
HFONT font, headingFont, emptyFont;
int dpi = 96;
std::vector<Item> items;
std::thread worker, painter, prober;
std::vector<std::pair<unsigned, std::wstring>> wanted;   // 縮小画像を待つ一覧。lockで守る
std::mutex lock;
std::condition_variable wake;
bool quitting = false;
unsigned nextId = 0;
std::wstring badReason;   // 最後に読めなかった画像とその理由
std::wstring gpuName;   // 使う見込みのGPU。空ならCPU
std::atomic<bool> cancel{false};
bool running = false, closing = false, probed = false;
std::wstring deviceText;   // 装置の行。2行目以降は詳細
bool warnDevice = false;   // 装置の行を目立たせる
std::unique_ptr<NasUnavailable> nasFailure;   // NASを選んだのにPCで変換した、最後の理由
bool onNas = false;        // 選んだ変換する場所。PNGとJPEGの間も覚えておく
std::atomic<unsigned> doneOnCpu{0};
std::wstring ini;
int sizeBy = ByScale;
bool cutout = false;   // 「透過」のタブを開いている
bool inspecting = false;   // 「解析」のタブを開いている
bool cutOnNas = false;   // 透過をNASで実行する
int finish = 0;   // Finishの番号
COLORREF fillColor = RGB(255, 255, 255), customColors[16];
std::wstring values[] = {L"2", L"3840", L"2160", L"8"};   // 指定方法ごとの値。画面に出ている分は、切り替えと保存のときに入れる
ULONGLONG switchedAt = 0;   // 「拡大開始」と「中止」が入れ替わった時刻
HWND focusBefore;           // 処理中に無効になる欄にあったフォーカス
HWND lineTip;               // 下の2行の全文
HWND algorithmTip;   // アルゴリズムの強みと弱み
int tipShown = -1;
int noisesFor = -1;   // ノイズ除去の選択肢がどのアルゴリズムのものか

HWND Get(int id) { return GetDlgItem(window, id); }
int Px(int v) { return MulDiv(v, dpi, 96); }
int Selected(int id) { return (int)SendMessageW(Get(id), CB_GETCURSEL, 0, 0); }
const wchar_t* Verb() { return cutout ? L"透過" : L"拡大"; }
bool Checked(int id) { return SendMessageW(Get(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
void Check(int id, bool on) { SendMessageW(Get(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
std::wstring Text(int id) { wchar_t s[64] = {}; GetWindowTextW(Get(id), s, 64); return s; }
// 下の2行の文字。切れるほど長くなるものは、全文をマウスを重ねたときに出す。
void SetLine(int id, const std::wstring& s, std::wstring full = L"") {
    SetWindowTextW(Get(id), s.c_str());
    TTTOOLINFOW tool = {};
    tool.uFlags = TTF_IDISHWND;
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    tool.uId = (UINT_PTR)Get(id);
    tool.lpszText = &full[0];
    SendMessageW(lineTip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
}
void Status(const std::wstring& s, const std::wstring& full = L"") { SetLine(ID_STATUS, s, full); }
// 使っている装置。NASからPCに切り替えたときは、その理由を先に出す
void ShowDevice() {
    const size_t end = deviceText.find(L'\n');
    std::wstring line = deviceText.substr(0, end), full = end == std::wstring::npos ? L"" : deviceText;
    if (nasFailure) {
        const std::wstring reason = nasFailure->shown + (nasFailure->cutout ? L"このPCで透過" : L"このPCで保存") + (running || cancel ? L"します" : L"しました");
        full = reason + L"\n" + nasFailure->detail + L"\n" + deviceText;
        line = reason + (warnDevice ? L"　" + line : L"");
    }
    SetLine(ID_DEVICE, line, full);
    InvalidateRect(Get(ID_DEVICE), nullptr, TRUE);
}
void ShowDevice(const std::wstring& s, bool warn) {
    deviceText = s;
    warnDevice = warn;
    ShowDevice();
}
std::wstring Describe(Size s) { return std::to_wstring(s.w) + L" × " + std::to_wstring(s.h); }

HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

// 開始前に、どの装置で処理するかを示す
void PreviewDevice() {
    if (inspecting) ShowDevice(L"解析はこのPCで行い、元画像は変更しません", false);
    else if (cutout && cutOnNas) ShowDevice(L"NAS", false);
    else if (!probed) ShowDevice(L"使えるGPUを調べています…", false);
    else if (!gpuName.empty()) ShowDevice(gpuName, false);
    else ShowDevice(L"使えるGPUが見つからないため、CPUで処理（とても遅い）\nCPUではTTAは使えません", true);
}

bool ReadTarget(Target& t) {
    t.by = sizeBy;
    const std::wstring s = Text(ID_VALUE);
    wchar_t* end = nullptr;
    t.value = wcstod(s.c_str(), &end);
    if (end == s.c_str() || *end) return false;
    if (t.by == ByMegapixel) return t.value >= 0.1 && t.value <= 256;
    return t.by == ByScale ? t.value >= 1 && t.value <= 16 : t.value >= 1 && t.value <= 65535 && t.value == std::floor(t.value);
}

void Redraw(size_t i) { ListView_RedrawItems(Get(ID_LIST), (int)i, (int)i); }

void RefreshSizes() {
    Target t;
    const bool ok = ReadTarget(t);
    for (size_t i = 0; i < items.size(); ++i) {
        std::wstring s;
        if (ok && !cutout && !inspecting) {
            const Size out = TargetSize(items[i].size, t);
            s = out.w < items[i].size.w || out.h < items[i].size.h ? L"元の方が大きい" : Describe(out);
        }
        items[i].output = s;
    }
    InvalidateRect(Get(ID_LIST), nullptr, TRUE);   // 空の一覧の案内も消す
}

bool Convertible() { return NasCan((Format)Selected(ID_FORMAT)); }

// 「解析」で選んでいる画像の番号
std::vector<size_t> Chosen() {
    std::vector<size_t> found;
    for (int i = -1; (i = ListView_GetNextItem(Get(ID_LIST), i, LVNI_SELECTED)) >= 0;) if ((size_t)i < items.size()) found.push_back((size_t)i);
    return found;
}

// 選んでいる画像の用途と解析結果。複数なら、フォーカスのある1枚（なければ最初の1枚）の結果を出す
void ShowInspection() {
    if (!inspecting) return;
    const auto chosen = Chosen();
    EnableWindow(Get(ID_USE), !chosen.empty());
    std::wstring text = items.empty() ? L"" : L"画像を選ぶと、用途の指定と結果がここに出ます。";
    int use = -1;
    if (!chosen.empty()) {
        size_t shown = chosen[0];
        for (size_t i : chosen) if (ListView_GetItemState(Get(ID_LIST), (int)i, LVIS_FOCUSED)) shown = i;
        const Item& item = items[shown];
        use = (int)item.use;
        for (size_t i : chosen) if (items[i].use != item.use) use = -1;   // 用途が混ざっている
        text = item.job.input.substr(item.job.input.find_last_of(L'\\') + 1) + (chosen.size() > 1 ? L"（" + std::to_wstring(chosen.size()) + L"枚を選択中）" : L"") + L"\n\n";
        text += item.inspection ? InspectionText(*item.inspection, item.use) : !item.inspectError.empty() ? L"解析できませんでした：" + item.inspectError : L"まだ解析していません。";
    }
    SendMessageW(Get(ID_USE), CB_SETCURSEL, use, 0);
    std::wstring lines;
    for (wchar_t c : text) lines += c == L'\n' ? L"\r\n" : std::wstring(1, c);
    std::wstring old(GetWindowTextLengthW(Get(ID_REPORT)) + 1, 0);
    old.resize(GetWindowTextW(Get(ID_REPORT), &old[0], (int)old.size()));
    if (old != lines) SetWindowTextW(Get(ID_REPORT), lines.c_str());   // 同じなら、スクロールの位置を保つ
}

void RefreshControls() {
    const HWND focus = GetFocus();   // 部品を無効にすると失われるので、先に調べる
    for (int id : std::initializer_list<int>{ID_TAB, ID_CUTTER, ID_COLOR, ID_FINISH, ID_FINISH + 1, ID_FINISH + 2, ID_RUN_LABEL, ID_RUN, ID_RUN + 1, ID_ALGORITHM, ID_NOISE_LABEL, ID_NOISE, ID_TTA, ID_VALUE, ID_UNIT, ID_FORMAT_LABEL, ID_FORMAT, ID_CONVERT_LABEL, ID_PLACE_LABEL}) EnableWindow(Get(id), !running);
    for (int i : {0, 1}) {   // PNGとJPEGはPCでしか保存しない
        EnableWindow(Get(ID_CONVERT + i), !running && Convertible());
        Check(ID_CONVERT + i, i == (onNas && Convertible()));
    }
    SetWindowTextW(Get(ID_HINT), Convertible() ? L"使えないときはこのPCで保存" : L"PNGとJPEGはこのPCで保存");
    for (int by : SizeBys) EnableWindow(Get(ID_BY + by), !running);
    for (int i : {0, 1}) EnableWindow(Get(ID_PLACE + i), !running);
    EnableWindow(Get(ID_START), !running && !items.empty());
    EnableWindow(Get(ID_CLEAR), !running && !items.empty());
    EnableWindow(Get(ID_STOP), running && !cancel);
    ShowWindow(Get(running ? ID_START : ID_STOP), SW_HIDE);
    ShowWindow(Get(running ? ID_STOP : ID_START), SW_SHOW);
    SetWindowTextW(Get(ID_COUNT), items.empty() ? L"" : (std::to_wstring(items.size()) + L" 枚").c_str());
    // フォーカスがどこにもないと、Escで中止できない。処理中は一覧に預けて、終わったら戻す
    const bool lost = focus && IsChild(window, focus) && !(IsWindowEnabled(focus) && IsWindowVisible(focus));
    if (running && lost && !focusBefore) focusBefore = focus;
    if (lost || (!running && focusBefore && focus == Get(ID_LIST))) SetFocus(!running && focusBefore ? focusBefore : Get(ID_LIST));
    if (!running) focusBefore = nullptr;
    ShowInspection();
}

// 進み具合の棒と1行目。拡大と保存を1つずつ数え、失敗した画像は両方済んだものとする。
void ShowProgress() {
    size_t scaled = 0, saved = 0, failed = 0;
    for (const Item& i : items) scaled += i.scaled, saved += i.finished && !i.failed, failed += i.failed;
    size_t position = failed;
    for (const Item& i : items) position += i.scaled || i.failed;
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, position + saved, 0);
    if (cancel) return;   // 「中止しています」を残す
    const std::wstring all = L" / " + std::to_wstring(items.size());
    Status(Verb() + (L" " + std::to_wstring(scaled)) + all + L"　保存 " + std::to_wstring(saved) + all + (failed ? L"　失敗 " + std::to_wstring(failed) : L""));
}

void ShowSummary() {
    if (inspecting) return;
    if (cutout) {
        const Cutter& c = Cutters()[Selected(ID_CUTTER)];
        SetWindowTextW(Get(ID_PROS), (std::wstring(L"強み：") + c.pros).c_str());
        SetWindowTextW(Get(ID_CONS), (std::wstring(L"弱み：") + c.cons).c_str());
        return;
    }
    const Algorithm& a = Algorithms()[Selected(ID_ALGORITHM)];
    SetWindowTextW(Get(ID_PROS), (std::wstring(L"強み：") + (a.shortPros ? a.shortPros : a.pros)).c_str());
    SetWindowTextW(Get(ID_CONS), (std::wstring(L"弱み：") + (a.shortCons ? a.shortCons : a.cons)).c_str());
}

// 指定方法に合わせて、単位、候補、前回の値を入れ替える
void SetSizeBy(int by) {
    sizeBy = by;
    for (int i : SizeBys) Check(ID_BY + i, i == by);
    HWND h = Get(ID_VALUE);
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    static const std::vector<const wchar_t*> choices[] = {{L"1.5", L"2", L"3", L"4"}, {L"1920", L"2560", L"3840", L"4096", L"7680"}, {L"1080", L"1440", L"2160", L"2880", L"4320"}, {L"1", L"2", L"4", L"8", L"16", L"32"}};
    for (const wchar_t* s : choices[by]) SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)s);
    SetWindowTextW(h, values[by].c_str());
    SetWindowTextW(Get(ID_UNIT), by == ByScale ? L"倍" : by == ByMegapixel ? L"MP" : L"px");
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
    ShowSummary();
}

// タブに合わせて、保存より上の部品を入れ替える
void ShowTab() {
    cutout = TabCtrl_GetCurSel(Get(ID_TAB)) == 1;
    inspecting = TabCtrl_GetCurSel(Get(ID_TAB)) == 2;
    for (int id : std::initializer_list<int>{ID_ALGORITHM, ID_NOISE_LABEL, ID_NOISE, ID_TTA, ID_BY + ByScale, ID_BY + ByLongEdge, ID_BY + ByShortEdge, ID_BY + ByMegapixel, ID_VALUE, ID_UNIT})
        ShowWindow(Get(id), cutout || inspecting ? SW_HIDE : SW_SHOW);
    for (int id : std::initializer_list<int>{ID_CUTTER, ID_RUN_LABEL, ID_RUN, ID_RUN + 1, ID_RUN_HINT, ID_FINISH, ID_FINISH + 1, ID_FINISH + 2, ID_FINISH_HINT}) ShowWindow(Get(id), cutout ? SW_SHOW : SW_HIDE);
    for (int id : std::initializer_list<int>{ID_PROS, ID_CONS, ID_LINE + 1, ID_LINE + 2, ID_HEADING + 1, ID_HEADING + 2, ID_FORMAT_LABEL, ID_FORMAT, ID_CONVERT_LABEL, ID_CONVERT, ID_CONVERT + 1, ID_HINT, ID_PLACE_LABEL, ID_PLACE, ID_PLACE + 1})
        ShowWindow(Get(id), inspecting ? SW_HIDE : SW_SHOW);
    for (int id : {ID_USE_LABEL, ID_USE, ID_REPORT}) ShowWindow(Get(id), inspecting ? SW_SHOW : SW_HIDE);
    ShowWindow(Get(ID_COLOR), cutout && finish == (int)Finish::Fill ? SW_SHOW : SW_HIDE);
    SetWindowTextW(Get(ID_HEADING + 1), cutout ? L"透明な部分" : L"大きさ");
    SetWindowTextW(Get(ID_START), inspecting ? L"解析開始" : cutout ? L"透過開始" : L"拡大開始");
    ShowSummary();
    RefreshSizes();
    nasFailure.reset();   // 前のタブの話を残さない
    PreviewDevice();
    ShowInspection();
}

// 透明な部分の仕上げ。色の欄は、塗りつぶすときだけ出す
void SetFinish(int which) {
    finish = which;
    for (int i : {0, 1, 2}) Check(ID_FINISH + i, i == which);
    const wchar_t* hints[] = {L"縁の半透明を残す", L"半透明をなくし、透明か不透明のどちらかにする", L"を背景にする"};
    const bool fill = which == (int)Finish::Fill;
    SetWindowTextW(Get(ID_FINISH_HINT), hints[which]);
    RECT r;
    GetClientRect(window, &r);
    MoveWindow(Get(ID_FINISH_HINT), r.right - Px(Panel) + Px(fill ? 144 : 16), Px(Top + 270), Px(fill ? 176 : 304), Px(26), TRUE);
    ShowWindow(Get(ID_COLOR), cutout && fill ? SW_SHOW : SW_HIDE);
}

void ChooseFill() {
    CHOOSECOLORW c = {};
    c.lStructSize = sizeof(c);
    c.hwndOwner = window;
    c.rgbResult = fillColor;
    c.lpCustColors = customColors;
    c.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (!ChooseColorW(&c)) return;
    fillColor = c.rgbResult;
    InvalidateRect(Get(ID_COLOR), nullptr, TRUE);
}

// 色の見本と、16進の値
void DrawColor(const DRAWITEMSTRUCT& d) {
    RECT r = d.rcItem;
    DrawFrameControl(d.hDC, &r, DFC_BUTTON, DFCS_BUTTONPUSH | (d.itemState & ODS_SELECTED ? DFCS_PUSHED : 0));
    RECT swatch = {r.left + Px(6), r.top + Px(6), r.left + Px(34), r.bottom - Px(6)};
    HBRUSH brush = CreateSolidBrush(fillColor);
    FillRect(d.hDC, &swatch, brush);
    DeleteObject(brush);
    FrameRect(d.hDC, &swatch, (HBRUSH)GetStockObject(GRAY_BRUSH));
    wchar_t text[8];
    swprintf(text, 8, L"#%02X%02X%02X", GetRValue(fillColor), GetGValue(fillColor), GetBValue(fillColor));
    HGDIOBJ old = SelectObject(d.hDC, font);
    SetBkMode(d.hDC, TRANSPARENT);
    SetTextColor(d.hDC, GetSysColor(d.itemState & ODS_DISABLED ? COLOR_GRAYTEXT : COLOR_BTNTEXT));
    RECT line = {swatch.right + Px(8), r.top, r.right, r.bottom};
    DrawTextW(d.hDC, text, -1, &line, DT_SINGLELINE | DT_VCENTER);
    SelectObject(d.hDC, old);
    if (d.itemState & ODS_FOCUS && !(d.itemState & ODS_NOFOCUSRECT)) { InflateRect(&r, -Px(3), -Px(3)); DrawFocusRect(d.hDC, &r); }
}

void SetRun(bool nas) {
    cutOnNas = nas;
    for (int i : {0, 1}) Check(ID_RUN + i, i == nas);
    SetWindowTextW(Get(ID_RUN_HINT), nas ? L"NASのGPU。動かないときはCPU" : L"GPU。動かないときはCPU");
    nasFailure.reset();
    PreviewDevice();
}

void HideTip() {
    if (tipShown < 0) return;
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    SendMessageW(algorithmTip, TTM_TRACKACTIVATE, FALSE, (LPARAM)&tool);
    tipShown = -1;
}

// アルゴリズムの強みと弱みを、設定にも開いた一覧にも重ならないよう、設定欄の左（画像の領域）に出す
void ShowTip(int algorithm) {
    if (algorithm == tipShown || algorithm < 0 || algorithm >= (int)Algorithms().size()) return;
    const Algorithm& a = Algorithms()[algorithm];
    std::wstring text = std::wstring(a.label) + L"\n強み：" + a.pros + L"\n弱み：" + a.cons;
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.hwnd = window;
    tool.lpszText = &text[0];
    SendMessageW(algorithmTip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
    RECT box, tip;
    GetWindowRect(Get(ID_ALGORITHM), &box);
    MONITORINFO screen = {};
    screen.cbSize = sizeof(screen);
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &screen);
    // 大きさは表示してからでないと正しく分からないので、いちばん広い場合の位置に出してから寄せる
    const int right = box.left - Px(16 + 6);
    SendMessageW(algorithmTip, TTM_TRACKPOSITION, 0, MAKELPARAM(right - Px(TipWidth + 20), box.top));
    SendMessageW(algorithmTip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&tool);
    GetWindowRect(algorithmTip, &tip);
    const int y = std::max((int)screen.rcWork.top, std::min((int)box.top, (int)(screen.rcWork.bottom - (tip.bottom - tip.top))));
    SendMessageW(algorithmTip, TTM_TRACKPOSITION, 0, MAKELPARAM(right - (tip.right - tip.left), y));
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
    SendMessageW(algorithmTip, TTM_SETMAXTIPWIDTH, 0, Px(TipWidth));
    SendMessageW(algorithmTip, WM_SETFONT, (WPARAM)font, FALSE);
    COMBOBOXINFO combo = {};
    combo.cbSize = sizeof(combo);
    SetWindowSubclass(Get(ID_ALGORITHM), WatchMouse, 0, 0);
    if (GetComboBoxInfo(Get(ID_ALGORITHM), &combo)) SetWindowSubclass(combo.hwndList, WatchMouse, 1, 0);

    lineTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX, 0, 0, 0, 0, window, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(lineTip, TTM_SETMAXTIPWIDTH, 0, Px(420));
    SendMessageW(lineTip, WM_SETFONT, (WPARAM)font, FALSE);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    for (int id : {ID_STATUS, ID_DEVICE}) {
        tool.uId = (UINT_PTR)Get(id);
        SendMessageW(lineTip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
    }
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

// rootは入れたフォルダー、pathはその中で今見ているフォルダー
void AddFolder(const std::wstring& path, const std::wstring& root, unsigned& bad) {
    WIN32_FIND_DATAW d;
    HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &d);
    if (find == INVALID_HANDLE_VALUE) { ++bad; return; }
    do {
        const std::wstring name = d.cFileName;
        if (name == L"." || name == L".." || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) AddFolder(path + L"\\" + name, root, bad);
        else if (IsImage(name)) AddFile(path + L"\\" + name, root, bad);
    } while (FindNextFileW(find, &d));
    FindClose(find);
}

// 拡大した画像を、一覧の元画像と入れ替える。続けて透過できる
void Replace(Item& item, const std::wstring& path) {
    Size size;
    try { size = ReadSize(path); }
    catch (const ImageError&) { return; }
    const auto parent = [](const std::wstring& s) { return s.substr(0, s.find_last_of(L'\\')); };
    if (!item.job.folder.empty()) {   // フォルダーの中の構造は、拡大前と同じ
        const size_t inside = parent(item.job.input).size() - item.job.folder.size();
        const std::wstring now = parent(path);
        item.job.folder = now.substr(0, now.size() - inside);
    }
    item.job.input = path;
    item.size = size;
    item.output.clear();
    item.inspection.reset();   // 中身が変わったので、解析し直す
    item.inspectError.clear();
    item.id = ++nextId;   // 作りかけの、元画像の縮小画像を受け取らない
    { std::lock_guard<std::mutex> hold(lock); wanted.push_back({item.id, path}); }
    wake.notify_one();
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
        else AddFolder(p, p, bad);
    }
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    RefreshSizes();
    RefreshControls();
    const std::wstring excluded = L"読めない " + std::to_wstring(bad) + L" 件を除外" + (badReason.empty() ? L"" : L"：" + badReason);
    Status(bad ? excluded : L"", bad ? excluded : L"");
}

void Post(size_t index, const std::wstring& text, bool finished, bool failed = false, const std::wstring& detail = L"", bool slow = false, bool scaled = false, const std::wstring& replace = L"") {
    auto* u = new Update{index, text, finished, failed, detail, slow, scaled, replace};
    if (!PostMessageW(window, WM_ITEM, 0, (LPARAM)u)) delete u;
}

// 「解析」の進み具合
void ShowInspected() {
    size_t done = 0, failed = 0;
    for (const Item& i : items) done += i.inspection != nullptr, failed += !i.inspectError.empty();
    SendMessageW(Get(ID_PROGRESS), PBM_SETPOS, done + failed, 0);
    if (!cancel) Status(L"解析 " + std::to_wstring(done) + L" / " + std::to_wstring(items.size()) + (failed ? L"　失敗 " + std::to_wstring(failed) : L""));
}

void StartInspection() {
    std::vector<std::pair<unsigned, std::wstring>> targets;
    for (Item& i : items) {
        i.inspection.reset();
        i.inspectError.clear();
        targets.push_back({i.id, i.job.input});
    }
    if (Chosen().empty()) ListView_SetItemState(Get(ID_LIST), 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);   // 結果がすぐ見えるように
    InvalidateRect(Get(ID_LIST), nullptr, FALSE);
    cancel = false;
    doneOnCpu = 0;
    running = true;
    SendMessageW(Get(ID_PROGRESS), PBM_SETRANGE32, 0, (LPARAM)targets.size());
    switchedAt = GetTickCount64();
    ShowInspected();
    RefreshControls();
    worker = std::thread([targets] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        unsigned done = 0, failed = 0;
        for (const auto& t : targets) {
            if (cancel) break;
            auto result = std::make_unique<Inspected>();
            result->id = t.first;
            try { result->inspection = std::make_shared<Inspection>(Inspect(t.second, cancel)); }
            catch (const ImageError& e) { result->error = e.message; }
            catch (const std::exception&) { result->error = L"メモリが足りません"; }
            if (cancel) break;   // 途中の値は出さない
            ++(result->inspection ? done : failed);
            if (PostMessageW(window, WM_INSPECTED, 0, (LPARAM)result.get())) result.release();
        }
        if (SUCCEEDED(com)) CoUninitialize();
        PostMessageW(window, WM_FINISHED, done, failed);
    });
}

void Start() {
    if (inspecting) { StartInspection(); return; }
    Settings s;
    s.cutout = cutout;
    s.cutter = (size_t)Selected(ID_CUTTER);
    s.cutOnNas = cutOnNas;
    s.finish = (Finish)finish;
    s.color = fillColor;
    s.algorithm = (size_t)Selected(ID_ALGORITHM);
    s.noise = NoiseLevel();
    s.tta = Checked(ID_TTA);
    s.format = (Format)Selected(ID_FORMAT);
    s.nas = onNas && Convertible();
    if (!ReadTarget(s.target) && !cutout) {
        MessageBoxW(window, L"倍率は1～16、長辺と短辺は1～65535の整数、MPは0.1～256で指定してください。", L"Snowshell Lite", MB_ICONINFORMATION);
        return;
    }
    for (bool cpu : {false, true}) {   // 途中でCPUに切り替わることもあるので両方要る。透過では、実行ファイルとモデルを見る
        const std::wstring exe = !cutout ? EnginePath(Algorithms()[s.algorithm], cpu) : cpu ? ModelPath(Cutters()[s.cutter]) : CutoutPath();
        if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MessageBoxW(window, (L"エンジンが見つかりません。\n" + exe).c_str(), L"Snowshell Lite", MB_ICONERROR);
        return;
    }
    if (Checked(ID_PLACE + 1)) {
        s.place = L"A:";
        try { CheckWritable(s.place); }
        catch (const ImageError& e) {
            MessageBoxW(window, (e.message + L"\n\n" + Verb() + L"は始めていません。A:\\ を使えるようにするか、保存先を「元画像と同じ」にしてください。").c_str(), L"Snowshell Lite", MB_ICONERROR);
            return;
        }
    }
    std::vector<Job> jobs;
    for (size_t i = 0; i < items.size(); ++i) {
        items[i].scaled = items[i].finished = items[i].failed = items[i].slow = false;
        items[i].detail.clear();
        items[i].status = L"待機";
        jobs.push_back(items[i].job);
    }
    InvalidateRect(Get(ID_LIST), nullptr, FALSE);
    cancel = false;
    doneOnCpu = 0;
    running = true;
    SendMessageW(Get(ID_PROGRESS), PBM_SETRANGE32, 0, (LPARAM)jobs.size() * 2);
    switchedAt = GetTickCount64();
    nasFailure.reset();
    PreviewDevice();
    ShowProgress();
    RefreshControls();
    worker = std::thread([jobs, s] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::atomic<unsigned> done{0}, failed{0};
        Batch batch;
        batch.device = [](const std::wstring& name, bool warn) {
            auto* text = new std::wstring(name);
            if (!PostMessageW(window, WM_DEVICE, warn, (LPARAM)text)) delete text;
        };
        batch.nas.switched = batch.cutNas.switched = [](const NasUnavailable& why) {
            auto* copy = new NasUnavailable(why);
            if (!PostMessageW(window, WM_NAS, 0, (LPARAM)copy)) delete copy;
        };
        std::vector<std::wstring> last(jobs.size());
        UpscaleAll(jobs, s, cancel, batch, [&](size_t i, State state, std::wstring t, const Result* r) {
            switch (state) {
            case State::Working:
                if (t.find(L"再試行 拡大中 ") != std::wstring::npos) t.erase(t.find(L"拡大中 "), 4);   // マスの幅に収める
                if (t != last[i]) Post(i, last[i] = t, false);
                break;
            case State::Scaled:
                Post(i, L"保存待ち", false, false, L"", false, true);
                break;
            case State::Done: {
                ++done;
                doneOnCpu += r->cpu;
                const size_t other = r->saved.find(L'（');   // 小さい方を選んだときの、もう一方
                std::wstring detail = (other == std::wstring::npos ? L"" : r->saved + L"\n") + (s.cutout ? L"透過：" : L"拡大：") + r->device + (r->note.empty() ? L"" : L"\n" + r->note);
                if (!r->converter.empty()) detail += L"\n変換：" + r->converter + (r->converterNote.empty() ? L"" : L"\n" + r->converterNote);
                Post(i, L"完了 " + r->saved.substr(0, other) + (r->converter.empty() ? L"" : L"（" + r->converter + L"）"), true, false, detail, r->cpu, false, s.cutout ? L"" : r->path);
                break;
            }
            case State::Failed:
                ++failed;
                Post(i, L"失敗：" + t, true, true);
                break;
            case State::Stopped:
                Post(i, L"中止", false);
            }
        });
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

// 空の一覧の案内
void DrawEmpty(HDC dc) {
    RECT r;
    GetClientRect(Get(ID_LIST), &r);
    SetBkMode(dc, TRANSPARENT);
    const int middle = r.bottom / 2;
    RECT line = {0, middle - Px(28), r.right, middle};
    HGDIOBJ old = SelectObject(dc, emptyFont);
    SetTextColor(dc, RGB(32, 32, 32));
    DrawTextW(dc, L"画像かフォルダーをここにドロップ", -1, &line, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    OffsetRect(&line, 0, Px(28));
    SelectObject(dc, font);
    SetTextColor(dc, Gray);
    DrawTextW(dc, L"PNG・JPEG・WebP・AVIF・BMP・TIFF・GIF", -1, &line, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, old);
}

LRESULT DrawItem(NMLVCUSTOMDRAW* d) {
    if (d->nmcd.dwDrawStage == CDDS_PREPAINT) return items.empty() ? CDRF_NOTIFYPOSTPAINT : CDRF_NOTIFYITEMDRAW;
    if (d->nmcd.dwDrawStage == CDDS_POSTPAINT && items.empty()) DrawEmpty(d->nmcd.hdc);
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
    if (inspecting) {
        const bool failed = !item.inspectError.empty();
        const std::wstring use = item.use ? Uses()[item.use].label : L"用途未指定";
        SetTextColor(dc, failed ? RGB(192, 32, 32) : item.inspection ? RGB(16, 124, 16) : Gray);
        DrawTextW(dc, failed ? L"解析失敗" : ((item.inspection ? L"済 " : L"") + use.substr(0, use.find(L'（'))).c_str(), -1, &line, style);
        SelectObject(dc, oldFont);
        return CDRF_SKIPDEFAULT;
    }
    SetTextColor(dc, item.failed ? RGB(192, 32, 32) : item.slow ? Orange : item.finished ? RGB(16, 124, 16) : item.status == L"待機" ? Gray : RGB(0, 95, 184));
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
    values[ByScale] = text(L"scale", L"2");
    values[ByLongEdge] = text(L"edge", L"3840");
    values[ByShortEdge] = text(L"short", L"2160");
    values[ByMegapixel] = text(L"mp", L"8");
    const int by = number(L"long_edge", 0);   // 名前は、倍率か長辺かの2択だったころのもの
    SetSizeBy(by == ByShortEdge || by == ByMegapixel ? by : by ? ByLongEdge : ByScale);
    SendMessageW(Get(ID_FORMAT), CB_SETCURSEL, std::min(4u, (unsigned)number(L"format", 0)), 0);
    const bool ramDisk = number(L"place", 0) == 1;
    Check(ID_PLACE, !ramDisk);
    Check(ID_PLACE + 1, ramDisk);
    onNas = number(L"nas", 0) == 1;
    const int cutter = number(L"cutter", 0);
    SendMessageW(Get(ID_CUTTER), CB_SETCURSEL, cutter >= 0 && cutter < (int)Cutters().size() ? cutter : 0, 0);
    TabCtrl_SetCurSel(Get(ID_TAB), std::min(2u, (unsigned)number(L"tab", 0)));
    const int color = number(L"fill_color", 0xffffff);
    fillColor = RGB(color >> 16 & 255, color >> 8 & 255, color & 255);
    SetRun(number(L"cut_nas", 0) == 1);
    SetFinish(std::min(2u, (unsigned)number(L"finish", 0)));
    ShowTab();
}

void SaveSettings() {
    auto put = [](const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(L"settings", key, v.c_str(), ini.c_str()); };
    put(L"algorithm", std::to_wstring(Selected(ID_ALGORITHM)));
    put(L"noise", std::to_wstring(NoiseLevel()));
    put(L"tta", Checked(ID_TTA) ? L"1" : L"0");
    values[sizeBy] = Text(ID_VALUE);
    put(L"long_edge", std::to_wstring(sizeBy));
    put(L"scale", values[ByScale]);
    put(L"edge", values[ByLongEdge]);
    put(L"short", values[ByShortEdge]);
    put(L"mp", values[ByMegapixel]);
    put(L"format", std::to_wstring(Selected(ID_FORMAT)));
    put(L"place", Checked(ID_PLACE + 1) ? L"1" : L"0");
    put(L"nas", onNas ? L"1" : L"0");
    put(L"cutter", std::to_wstring(Selected(ID_CUTTER)));
    put(L"finish", std::to_wstring(finish));
    put(L"fill_color", std::to_wstring(GetRValue(fillColor) << 16 | GetGValue(fillColor) << 8 | GetBValue(fillColor)));
    put(L"cut_nas", cutOnNas ? L"1" : L"0");
    put(L"tab", inspecting ? L"2" : cutout ? L"1" : L"0");
    put(L"category", TabCtrl_GetCurSel(category) == 1 ? L"1" : L"0");
    WritePrivateProfileStringW(L"settings", L"gpu", nullptr, ini.c_str());   // 装置を選べたころの設定は使わない
}

void Create() {
    // 作る順がTabの順になる
    Add(L"STATIC", L"", SS_CENTERIMAGE, ID_COUNT);
    Add(L"BUTTON", L"一覧を空にする", WS_TABSTOP, ID_CLEAR);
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
    const DWORD label = SS_CENTERIMAGE | SS_NOPREFIX, info = label | SS_ENDELLIPSIS;
    const HWND tab = Add(WC_TABCONTROLW, L"", TCS_FIXEDWIDTH | WS_TABSTOP | WS_CLIPSIBLINGS, ID_TAB);
    TabCtrl_SetItemSize(tab, Px(100), Px(24));
    for (int i : {0, 1, 2}) {
        wchar_t name[8];
        lstrcpyW(name, i == 2 ? L"解析" : i ? L"透過" : L"拡大");
        TCITEMW item = {};
        item.mask = TCIF_TEXT;
        item.pszText = name;
        TabCtrl_InsertItem(tab, i, &item);
    }
    const wchar_t* headings[] = {L"", L"大きさ", L"保存"};   // 1つ目の見出しは、タブが兼ねる
    for (int i = 0; i < 3; ++i) {
        if (i) SendMessageW(Add(L"STATIC", headings[i], label, ID_HEADING + i), WM_SETFONT, (WPARAM)headingFont, FALSE);
        Add(L"STATIC", L"", 0, ID_LINE + i);
    }
    Add(L"COMBOBOX", L"", drop, ID_ALGORITHM);
    for (const Algorithm& a : Algorithms()) SendMessageW(Get(ID_ALGORITHM), CB_ADDSTRING, 0, (LPARAM)a.label);
    Add(L"COMBOBOX", L"", drop, ID_CUTTER);
    for (const Cutter& c : Cutters()) SendMessageW(Get(ID_CUTTER), CB_ADDSTRING, 0, (LPARAM)c.label);
    Add(L"STATIC", L"", info, ID_PROS);
    Add(L"STATIC", L"", info, ID_CONS);
    Add(L"STATIC", L"実行する場所", label, ID_RUN_LABEL);
    Add(L"BUTTON", L"このPC", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP, ID_RUN);
    Add(L"BUTTON", L"NAS", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_RUN + 1);
    Add(L"STATIC", L"", label, ID_RUN_HINT);
    Add(L"BUTTON", L"そのまま", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP, ID_FINISH);
    Add(L"BUTTON", L"完全透過", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_FINISH + 1);
    Add(L"BUTTON", L"塗りつぶし", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_FINISH + 2);
    Add(L"BUTTON", L"塗りつぶす色", BS_OWNERDRAW | WS_TABSTOP | WS_GROUP, ID_COLOR);
    Add(L"STATIC", L"", label, ID_FINISH_HINT);
    Add(L"STATIC", L"用途", label, ID_USE_LABEL);
    Add(L"COMBOBOX", L"", drop, ID_USE);
    for (const Use& u : Uses()) SendMessageW(Get(ID_USE), CB_ADDSTRING, 0, (LPARAM)u.label);
    Add(L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_TABSTOP, ID_REPORT);
    Add(L"STATIC", L"ノイズ除去", label, ID_NOISE_LABEL);
    Add(L"COMBOBOX", L"", drop, ID_NOISE);
    Add(L"BUTTON", L"高品質（TTA・約8倍の時間）", BS_AUTOCHECKBOX | WS_TABSTOP, ID_TTA);
    Add(L"BUTTON", L"倍率", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP, ID_BY + ByScale);
    Add(L"BUTTON", L"長辺", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_BY + ByLongEdge);
    Add(L"BUTTON", L"短辺", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_BY + ByShortEdge);
    Add(L"BUTTON", L"MP", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_BY + ByMegapixel);
    Add(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_GROUP, ID_VALUE);
    Add(L"STATIC", L"", label, ID_UNIT);
    Add(L"STATIC", L"形式", label, ID_FORMAT_LABEL);
    Add(L"COMBOBOX", L"", drop, ID_FORMAT);
    for (const wchar_t* s : {L"PNG", L"WebP（可逆）", L"JPEG（品質95）", L"AVIF（4:4:4・高画質）", L"AVIFとWebPの小さい方"}) SendMessageW(Get(ID_FORMAT), CB_ADDSTRING, 0, (LPARAM)s);
    for (int id : {ID_ALGORITHM, ID_CUTTER, ID_NOISE, ID_VALUE, ID_FORMAT, ID_USE}) {   // 閉じたときの高さを26に揃える
        RECT r;
        SendMessageW(Get(id), CB_SETITEMHEIGHT, (WPARAM)-1, Px(18));
        MoveWindow(Get(id), 0, 0, Px(100), Px(300), FALSE);
        GetWindowRect(Get(id), &r);   // 枠の太さは環境で違うので、測って差を引く
        SendMessageW(Get(id), CB_SETITEMHEIGHT, (WPARAM)-1, Px(18) + Px(26) - (r.bottom - r.top));
    }
    Add(L"STATIC", L"変換する場所", label, ID_CONVERT_LABEL);
    Add(L"BUTTON", L"このPC", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP, ID_CONVERT);
    Add(L"BUTTON", L"NAS", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_CONVERT + 1);
    Add(L"STATIC", L"", label, ID_HINT);
    Add(L"STATIC", L"保存先", label, ID_PLACE_LABEL);
    Add(L"BUTTON", L"元画像と同じ", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP, ID_PLACE);
    Add(L"BUTTON", L"A:\\", BS_AUTORADIOBUTTON | BS_PUSHLIKE, ID_PLACE + 1);
    Add(L"BUTTON", L"拡大開始", BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, ID_START);
    Add(L"BUTTON", L"中止", WS_TABSTOP, ID_STOP);
    Add(PROGRESS_CLASSW, L"", 0, ID_PROGRESS);
    Add(L"STATIC", L"", info | SS_NOTIFY, ID_STATUS);
    Add(L"STATIC", L"", info | SS_NOTIFY, ID_DEVICE);
    CreateTip();
    Load();
    PreviewDevice();
    RefreshControls();
    DragAcceptFiles(window, TRUE);
    painter = std::thread(PaintLoop);
    prober = std::thread([] {
        const auto gpus = ListGpus();
        const Gpu* gpu = PickGpu(gpus);
        auto* found = new std::wstring(gpu ? gpu->name : L"");
        if (!PostMessageW(window, WM_GPUS, 0, (LPARAM)found)) delete found;
    });
}

void Layout() {
    RECT r;
    GetClientRect(window, &r);
    const int left = r.right - Px(Panel), bottom = r.bottom;   // 設定欄の左端と、画面の下端
    auto place = [](int id, int x, int y, int cx, int cy) { MoveWindow(Get(id), x, y, cx, cy, TRUE); };
    auto set = [&](int id, int x, int y, int cx, int cy) { place(id, left + Px(x), Px(y), Px(cx), Px(cy)); };
    place(ID_COUNT, Px(16), Px(12), Px(120), Px(28));
    place(ID_CLEAR, left - Px(16 + 112), Px(12), Px(112), Px(28));
    place(ID_LIST, Px(16), Px(48), left - Px(32), bottom - Px(48 + 68));
    place(ID_PROGRESS, Px(16), bottom - Px(56), left - Px(32), Px(4));
    place(ID_STATUS, Px(16), bottom - Px(46), left - Px(32), Px(18));
    place(ID_DEVICE, Px(16), bottom - Px(28), left - Px(32), Px(18));
    if (items.empty()) InvalidateRect(Get(ID_LIST), nullptr, TRUE);   // 中央の案内を描き直す

    place(ID_LINE, left, 0, 1, bottom);
    set(ID_TAB, 16, 12, 304, 30);
    set(ID_CUTTER, 16, Top + 44, 304, 300);
    set(ID_USE_LABEL, 16, Top + 44, 40, 26);
    set(ID_USE, 64, Top + 44, 256, 300);
    place(ID_REPORT, left + Px(16), Px(Top + 82), Px(304), std::max(0, bottom - Px(Top + 82 + 68)));
    set(ID_RUN_LABEL, 16, Top + 120, 88, 30);
    for (int i : {0, 1}) set(ID_RUN + i, 112 + 104 * i, Top + 120, 104, 30);
    set(ID_RUN_HINT, 112, Top + 152, 208, 18);
    for (int i : {0, 1, 2}) set(ID_FINISH + i, 16 + 101 * i, Top + 232, i < 2 ? 101 : 102, 30);
    set(ID_COLOR, 16, Top + 270, 120, 26);
    SetFinish(finish);
    set(ID_ALGORITHM, 16, Top + 44, 304, 300);
    set(ID_PROS, 16, Top + 74, 304, 18);
    set(ID_CONS, 16, Top + 92, 304, 18);
    set(ID_NOISE_LABEL, 16, Top + 120, 88, 26);
    set(ID_NOISE, 112, Top + 120, 208, 300);
    set(ID_TTA, 16, Top + 152, 304, 22);
    set(ID_LINE + 1, 16, Top + 188, 304, 1);
    set(ID_HEADING + 1, 16, Top + 204, 304, 20);
    for (int by : SizeBys) set(ID_BY + by, 16 + 76 * by, Top + 232, 76, 30);
    set(ID_VALUE, 16, Top + 270, 120, 300);
    set(ID_UNIT, 144, Top + 270, 40, 26);
    set(ID_LINE + 2, 16, Top + 312, 304, 1);
    set(ID_HEADING + 2, 16, Top + 328, 304, 20);
    set(ID_FORMAT_LABEL, 16, Top + 356, 88, 26);
    set(ID_FORMAT, 112, Top + 356, 208, 300);
    set(ID_CONVERT_LABEL, 16, Top + 390, 88, 30);
    for (int i : {0, 1}) set(ID_CONVERT + i, 112 + 104 * i, Top + 390, 104, 30);
    set(ID_HINT, 112, Top + 422, 208, 18);
    set(ID_PLACE_LABEL, 16, Top + 448, 88, 30);
    for (int i : {0, 1}) set(ID_PLACE + i, 112 + 104 * i, Top + 448, 104, 30);
    for (int id : {ID_START, ID_STOP}) place(id, left + Px(16), bottom - Px(16 + 40), Px(304), Px(40));
}

// 終えてよければtrue。処理中なら中止し、済んだときにframeへWM_CLOSEを送る
bool QuitImages() {
    if (!running) return true;
    closing = true;
    cancel = true;
    Status(L"中止して終了します");
    RefreshControls();
    return false;
}

// クライアント領域の大きさ（96dpi）から、枠を含むウィンドウの大きさを求める
SIZE WindowSize(int w, int h) {
    RECT r = {0, 0, Px(w), Px(h)};
    AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
    return {r.right - r.left, r.bottom - r.top};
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
    case DM_GETDEFID:   // Enterで開始する
        return MAKELRESULT(ID_START, DC_HASDEFID);
    case WM_CTLCOLORSTATIC: {
        const int id = GetDlgCtrlID((HWND)lp);
        if (id >= ID_LINE && id < ID_LINE + 3) return (LRESULT)GetSysColorBrush(COLOR_3DLIGHT);
        SetBkMode((HDC)wp, TRANSPARENT);
        if (id == ID_DEVICE) SetTextColor((HDC)wp, warnDevice || nasFailure ? Orange : Gray);
        if (id == ID_PROS || id == ID_CONS || id == ID_HINT || id == ID_RUN_HINT || id == ID_FINISH_HINT) SetTextColor((HDC)wp, Gray);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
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
        SetForegroundWindow(frame);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_ALGORITHM:
            if (HIWORD(wp) == CBN_SELCHANGE) FillNoise(-99);
            if (HIWORD(wp) == CBN_SELCHANGE || HIWORD(wp) == CBN_DROPDOWN) ShowTip(Selected(ID_ALGORITHM));   // キーボードで選ぶときも出す
            if (HIWORD(wp) == CBN_CLOSEUP || HIWORD(wp) == CBN_KILLFOCUS) HideTip();
            // Escなどで一覧を閉じると、選択が変わってもCBN_SELCHANGEが来ないことがある
            if (HIWORD(wp) == CBN_CLOSEUP) PostMessageW(h, WM_CHOSEN, 0, 0);
            break;
        case ID_CUTTER:
            // 閉じたあとに選択が変わることもあるので、後で読む
            if (HIWORD(wp) == CBN_SELCHANGE || HIWORD(wp) == CBN_CLOSEUP) PostMessageW(h, WM_CHOSEN, 0, 0);
            break;
        case ID_USE:
            if (HIWORD(wp) == CBN_SELCHANGE && Selected(ID_USE) >= 0) {
                for (size_t i : Chosen()) { items[i].use = (size_t)Selected(ID_USE); Redraw(i); }
                ShowInspection();
            }
            break;
        case ID_FORMAT:
            if (HIWORD(wp) == CBN_SELCHANGE || HIWORD(wp) == CBN_CLOSEUP) PostMessageW(h, WM_CHOSEN, 0, 0);
            break;
        case ID_FINISH: case ID_FINISH + 1: case ID_FINISH + 2:
            if (!running) SetFinish(LOWORD(wp) - ID_FINISH);
            break;
        case ID_COLOR:
            if (!running) ChooseFill();
            break;
        case ID_RUN: case ID_RUN + 1:
            if (!running) SetRun(LOWORD(wp) == ID_RUN + 1);
            break;
        case ID_CONVERT: case ID_CONVERT + 1:
            onNas = LOWORD(wp) == ID_CONVERT + 1;
            break;
        case ID_BY + ByScale: case ID_BY + ByLongEdge: case ID_BY + ByShortEdge: case ID_BY + ByMegapixel:
            if (LOWORD(wp) == ID_BY + sizeBy) break;
            values[sizeBy] = Text(ID_VALUE);
            SetSizeBy(LOWORD(wp) - ID_BY);
            RefreshSizes();
            break;
        case ID_VALUE:
            if (HIWORD(wp) == CBN_EDITCHANGE) RefreshSizes();
            // 選択直後はまだ文字列が変わっていないので、後で更新する
            else if (HIWORD(wp) == CBN_SELCHANGE) PostMessageW(h, WM_COMMAND, MAKEWPARAM(LOWORD(wp), CBN_EDITCHANGE), lp);
            break;
        case ID_START: case ID_STOP: case IDCANCEL:
            // 同じ場所で入れ替わるので、ダブルクリックや入れ替わりぎわのクリックで逆の操作をしない
            if (LOWORD(wp) != IDCANCEL && GetTickCount64() - switchedAt < GetDoubleClickTime()) break;
            if (LOWORD(wp) == ID_START) { if (!running && !items.empty()) Start(); break; }
            if (running && !cancel) { cancel = true; Status(L"中止しています"); RefreshControls(); }
            break;
        case ID_CLEAR: if (!running) { ClearItems(); RefreshControls(); Status(L""); } break;
        }
        return 0;
    case WM_DRAWITEM:
        if (wp == ID_COLOR) DrawColor(*(const DRAWITEMSTRUCT*)lp);
        return TRUE;
    case WM_NOTIFY: {
        auto* n = (NMHDR*)lp;
        if (n->idFrom == ID_TAB && n->code == TCN_SELCHANGE) { HideTip(); ShowTab(); return 0; }
        if (n->idFrom == ID_LIST && n->code == LVN_ITEMCHANGED) { PostMessageW(h, WM_SELECTED, 0, 0); return 0; }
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
            if (items.empty()) {   // 「一覧を空にする」と同じ状態にして、案内を出す
                ClearItems();
                Status(L"");
                InvalidateRect(n->hwndFrom, nullptr, TRUE);
            }
            RefreshControls();
        }
        return 0;
    }
    case WM_ITEM: {
        std::unique_ptr<Update> u((Update*)lp);
        const bool scaled = items[u->index].scaled;
        items[u->index].status = u->text;
        items[u->index].scaled = scaled || u->scaled;
        items[u->index].failed = u->failed;
        items[u->index].detail = u->detail;
        items[u->index].slow = u->slow;
        items[u->index].finished = u->finished;
        if (!u->replace.empty()) Replace(items[u->index], u->replace);
        if (u->finished || items[u->index].scaled != scaled) ShowProgress();
        Redraw(u->index);
        return 0;
    }
    case WM_SELECTED: {   // 1回の操作で何度も届くので、まとめて1度だけ出す
        MSG m;
        while (PeekMessageW(&m, h, WM_SELECTED, WM_SELECTED, PM_REMOVE)) {}
        ShowInspection();
        return 0;
    }
    case WM_INSPECTED: {
        std::unique_ptr<Inspected> r((Inspected*)lp);
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].id != r->id) continue;
            items[i].inspection = r->inspection;
            items[i].inspectError = r->error;
            Redraw(i);
        }
        ShowInspected();
        ShowInspection();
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
            if (items[i].picture) DeleteObject(items[i].picture);
            items[i].picture = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (items[i].picture) memcpy(bits, p->pixels.data(), p->pixels.size());
            items[i].pictureSize = p->size;
            Redraw(i);
        }
        return 0;
    }
    case WM_GPUS: {
        std::unique_ptr<std::wstring> found((std::wstring*)lp);
        gpuName = *found;
        probed = true;
        if (!running) PreviewDevice();
        return 0;
    }
    case WM_DEVICE: {
        std::unique_ptr<std::wstring> text((std::wstring*)lp);
        ShowDevice(*text, wp != 0);
        return 0;
    }
    case WM_NAS:
        nasFailure.reset((NasUnavailable*)lp);
        ShowDevice();
        return 0;
    case WM_CHOSEN:
        if (Selected(ID_ALGORITHM) != noisesFor) FillNoise(-99);
        ShowSummary();
        RefreshControls();
        return 0;
    case WM_FINISHED:
        worker.join();
        running = false;
        switchedAt = GetTickCount64();
        if (closing) { PostMessageW(frame, WM_CLOSE, 0, 0); return 0; }
        Status((cancel ? L"中止：成功 " : L"終了：成功 ") + std::to_wstring(wp) + L" 枚" + (doneOnCpu ? L"（うちCPU " + std::to_wstring(doneOnCpu) + L" 枚）" : L"") + L"、失敗 " + std::to_wstring(lp) + L" 枚");
        ShowDevice();
        RefreshControls();
        FlashWindow(frame, TRUE);
        return 0;
    case WM_DESTROY:
        SaveSettings();
        { std::lock_guard<std::mutex> hold(lock); quitting = true; }
        wake.notify_all();
        painter.join();
        prober.join();
        return 0;
    }
    return DefWindowProcW(h, message, wp, lp);
}

HWND Page() { return TabCtrl_GetCurSel(category) == 1 ? audioPage : window; }

// 画像と音源を入れ替える。隠れた側の処理は、そのまま続く
void ShowPage() {
    HideTip();
    const HWND shown = Page();
    ShowWindow(shown == window ? audioPage : window, SW_HIDE);
    ShowWindow(shown, SW_SHOW);
    SetFocus(GetDlgItem(shown, ID_LIST));   // 一覧の番号は、どちらのページも同じ
}

void SelectPage(int i) {
    TabCtrl_SetCurSel(category, i);
    ShowPage();
}

LRESULT CALLBACK FrameProcedure(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_CREATE: {
        frame = h;
        category = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_FIXEDWIDTH, 0, 0, 10, 10, h, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(category, WM_SETFONT, (WPARAM)headingFont, FALSE);
        TabCtrl_SetItemSize(category, Px(120), Px(28));
        for (int i : {0, 1}) {
            wchar_t name[8];
            lstrcpyW(name, i ? L"音源" : L"画像");
            TCITEMW item = {};
            item.mask = TCIF_TEXT;
            item.pszText = name;
            TabCtrl_InsertItem(category, i, &item);
        }
        if (!CreateWindowExW(WS_EX_CONTROLPARENT, L"SnowshellImages", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, h, nullptr, GetModuleHandleW(nullptr), nullptr)) return -1;
        audioPage = CreateAudioPage(h, dpi, {font, headingFont, emptyFont});
        if (!audioPage) return -1;
        DragAcceptFiles(h, TRUE);
        SelectPage(GetPrivateProfileIntW(L"settings", L"category", 0, ini.c_str()) == 1);
        return 0;
    }
    case WM_SIZE: {
        HideTip();
        const int width = LOWORD(lp), height = HIWORD(lp);
        MoveWindow(category, Px(8), Px(6), width - Px(16), Px(Head - 6), TRUE);
        for (HWND page : {window, audioPage}) MoveWindow(page, 0, Px(Head), width, std::max(0, height - Px(Head)), TRUE);
        return 0;
    }
    case WM_MOVE:
        HideTip();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) HideTip();
        else SetFocus(focusInFrame && IsChild(h, focusInFrame) && IsWindowVisible(focusInFrame) ? focusInFrame : GetDlgItem(Page(), ID_LIST));
        if (LOWORD(wp) == WA_INACTIVE) focusInFrame = GetFocus();
        return 0;
    case WM_GETMINMAXINFO: {
        const SIZE least = WindowSize(800, 560 + Head);
        ((MINMAXINFO*)lp)->ptMinTrackSize = {least.cx, least.cy};
        return 0;
    }
    case WM_NOTIFY:
        if (((NMHDR*)lp)->hwndFrom == category && ((NMHDR*)lp)->code == TCN_SELCHANGE) ShowPage();
        return 0;
    case WM_DROPFILES:   // 「画像」「音源」の横に落とされたもの
        return SendMessageW(Page(), message, wp, lp);
    case WM_CLOSE: {
        const bool images = QuitImages(), audio = QuitAudio();   // 両方に中止を伝える。済んだ側が、もう一度WM_CLOSEを送ってくる
        if (images && audio) DestroyWindow(h);
        return 0;
    }
    case WM_DESTROY:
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
    auto makeFont = [](double points, int weight) { return CreateFontW(-(int)(points * dpi / 72 + 0.5), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Yu Gothic UI"); };
    font = makeFont(9, FW_NORMAL);
    headingFont = makeFont(10.5, FW_BOLD);
    emptyFont = makeFont(12, FW_NORMAL);
    ini = AppFolder() + L"\\snowshell-lite.ini";
    WNDCLASSW c = {};
    c.lpfnWndProc = Procedure;
    c.hInstance = instance;
    c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    c.lpszClassName = L"SnowshellImages";
    RegisterClassW(&c);
    c.lpfnWndProc = FrameProcedure;
    c.lpszClassName = L"SnowshellLite";
    RegisterClassW(&c);
    // 下端の開始ボタンが画面の外に出ないよう、作業領域の中央に置く
    RECT area;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    SIZE size = WindowSize(1040, 648 + Head);
    size = {std::min(size.cx, area.right - area.left), std::min(size.cy, area.bottom - area.top)};
    HWND h = CreateWindowExW(0, c.lpszClassName, L"Snowshell Lite", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        (area.left + area.right - size.cx) / 2, (area.top + area.bottom - size.cy) / 2, size.cx, size.cy, nullptr, nullptr, instance, nullptr);
    if (!h) return 1;
    ShowWindow(h, show);

    int count = 0;   // exeのアイコンへ落とされたファイルも受け取る
    if (LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count)) {
        std::vector<std::wstring> images, audio;
        for (int i = 1; i < count; ++i) (IsAudio(args[i]) ? audio : images).push_back(args[i]);
        LocalFree(args);
        if (!audio.empty()) AddAudio(audio);
        if (!images.empty()) AddPaths(images);
        if (audio.empty() != images.empty()) SelectPage(!audio.empty());
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_TAB && GetKeyState(VK_CONTROL) < 0) {   // Ctrl+Tabで画像と音源を切り替える
            SelectPage(!TabCtrl_GetCurSel(category));
            continue;
        }
        if (!IsDialogMessageW(Page(), &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    CoUninitialize();
    return 0;
}
