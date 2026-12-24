// 画像の読み書き。WebPは同梱のlibwebp、それ以外はWindows標準のWICを使う。
#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "Plan.h"

enum class Format { Png, Webp, Jpeg };   // Webpは可逆
const unsigned WebpMaxEdge = 16383;

struct ImageError { std::wstring message; };

std::wstring WindowsError(DWORD code);
Size ReadSize(const std::wstring& path);   // 向き情報を反映した大きさ
bool HasAlpha(const std::wstring& path);
void Normalize(const std::wstring& in, const std::wstring& png);   // エンジンに渡すPNGを作る
std::vector<BYTE> ReadPixels(const std::wstring& path, Size& size);   // 32bit BGRA
void WritePixels(const std::wstring& png, Size size, const std::vector<BYTE>& pixels, bool alpha);
// 必要なら縮小して保存する。sourceの色プロファイルを引き継ぐ。
void SaveFinal(const std::wstring& in, const std::wstring& out, Size size, Format format, const std::wstring& source);
// 長辺がedgeに収まる縮小画像。白地に重ねた32bit BGRを返す。
std::vector<BYTE> Thumbnail(const std::wstring& path, unsigned edge, Size& size);
bool IsBlack(const std::wstring& path, int threshold);
