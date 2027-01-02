// 「音源」のページ。画像のページとは、一覧も処理も別に持つ。監査そのものはNASの worker-python が行う。
#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct Fonts { HFONT normal, heading, empty; };

HWND CreateAudioPage(HWND parent, int dpi, const Fonts& fonts);
bool IsAudio(const std::wstring& name);   // 受け付ける拡張子か
void AddAudio(const std::vector<std::wstring>& paths);
bool QuitAudio();   // 終えてよければtrue。監査中なら中止し、済んだときに親へWM_CLOSEを送る
