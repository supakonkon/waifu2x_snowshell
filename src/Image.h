// Windows標準の画像機能（WIC）だけを使う読み書き。
#pragma once
#include <windows.h>
#include <string>
#include "Plan.h"

struct ImageError { std::wstring message; };

std::wstring WindowsError(DWORD code);
Size ReadSize(const std::wstring& path);   // 向き情報を反映した大きさ
bool HasAlpha(const std::wstring& path);
void Normalize(const std::wstring& in, const std::wstring& png);   // エンジンに渡すPNGを作る
// 必要なら縮小して保存する。sourceの色プロファイルを引き継ぐ。
void SaveFinal(const std::wstring& in, const std::wstring& out, Size size, bool jpeg, const std::wstring& source);
bool IsBlack(const std::wstring& path, int threshold);
