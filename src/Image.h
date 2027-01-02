// 画像の読み書き。WebPは同梱のlibwebp、AVIFは同梱のlibavifとlibaom、それ以外はWindows標準のWICを使う。
#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include <vector>
#include "Plan.h"

enum class Format { Png, Webp, Jpeg, Avif, Smaller };   // 設定は添字で保存しているので、追加は末尾に。Webpは可逆、SmallerはAvifとWebpの小さい方
const unsigned WebpMaxEdge = 16383;
const unsigned AvifMaxEdge = 32768, AvifMaxPixels = 16384 * 16384;   // これより大きいと、libavifを使うソフトの既定の設定では開けない

struct ImageError { std::wstring message; };
struct Saved { Format format; std::wstring note; };   // 実際の形式。noteは形式とサイズ。Smallerのときは（）の中にもう一方のサイズなど

std::wstring WindowsError(DWORD code);
std::wstring FromUtf8(const std::string& s);
std::wstring FileSize(size_t bytes);   // 画面に出す形。例: 3.1MB
Size ReadSize(const std::wstring& path);   // 向き情報を反映した大きさ
bool HasAlpha(const std::wstring& path);
std::vector<BYTE> ReadIcc(const std::wstring& path);   // 出力に引き継ぐ色プロファイル。なければ空
void Normalize(const std::wstring& in, const std::wstring& png);   // エンジンに渡すPNGを作る
std::vector<BYTE> ReadPixels(const std::wstring& path, Size& size);   // 32bit BGRA
void WritePixels(const std::wstring& png, Size size, const std::vector<BYTE>& pixels, bool alpha);
// 必要なら縮小して保存する。sourceの色プロファイルを引き継ぐ。
// cancelはWebPとAVIFのエンコード中だけ見る。立ったらファイルを作らずに戻る。
Saved SaveFinal(const std::wstring& in, const std::wstring& out, Size size, Format format, const std::wstring& source, const std::atomic<bool>* cancel = nullptr);
// 長辺がedgeに収まる縮小画像。白地に重ねた32bit BGRを返す。
std::vector<BYTE> Thumbnail(const std::wstring& path, unsigned edge, Size& size);
// 切り抜いたあとの、透明な部分の仕上げ。設定は番号で保存しているので、追加は末尾に
enum class Finish { Keep, Hard, Fill };   // そのまま、半透明をなくす、色で塗りつぶす
// 前景ほど白いマスクで切り抜く。縁の半透明の画素からは、背景の色を抜く。元からの透明は残す。
void CutOut(const std::wstring& image, const std::wstring& mask, const std::wstring& png, Finish finish = Finish::Keep, COLORREF color = 0);
// 解析で出す実測値
struct Inspection {
    std::wstring format, profile;   // profileはICCプロファイルの名前。なければ空
    size_t bytes = 0;
    Size size, drawn;               // どちらも向きを反映した後。drawnは完全に透明ではない画素を囲む範囲
    int orientation = 1;            // EXIFの向きの番号
    bool alpha = false, touches[4] = {};   // touchesは、drawnが画像の上下左右の端に接するか
    double clear = 0, partial = 0;  // 透明と半透明の画素の割合
};
// 元のファイルを読むだけで、書き換えない。中止されたら途中の値を返す。
Inspection Inspect(const std::wstring& path, const std::atomic<bool>& cancel);
bool IsBlack(const std::wstring& path, int threshold);
