// 「解析」のタブで出す、用途ごとの確認ポイントと結果の文章。測るのは Image.cpp の Inspect。
#pragma once
#include "Image.h"

struct Use { const wchar_t* label; const wchar_t* points; };

inline const std::vector<Use>& Uses() {
    static const std::vector<Use> list = {
        {L"未指定", L"用途を選ぶと、見る所が出ます。"},
        {L"Character Face（顔）", L"・目と髪の細い線がつぶれていないか\n・画像の中で顔が十分に大きいか（全体のMPは顔の大きさではない）\n・光のにじみと、瞳の反射や頬の赤みを取り違えていないか"},
        {L"Character Body（全身）", L"・頭の先と足先が切れていないか\n・衣装の境目と装飾が読み取れるか\n・黒い服が灰色に浮いていないか\n・顔の素材と、髪や肌の色が食い違っていないか"},
        {L"Style Face（顔の画風）", L"・目の描き方、線の色と太さが残っているか\n・肌と髪の塗りの階調が残っているか\n・淡さ、頬の色、ハイライトは画風かもしれない（欠点と決めない）"},
        {L"Style Body（全身の画風）", L"・皺と陰影の硬さ、反射光が残っているか\n・画面全体の配色が、写したい画風どおりか\n・強い照明が、そのまま写るおそれがないか"},
    };
    return list;
}

// 改行は\n。拡大や補正を勧める判定はしない
inline std::wstring InspectionText(const Inspection& i, size_t use) {
    auto number = [](double v, int digits) { wchar_t s[32]; swprintf(s, 32, L"%.*f", digits, v); return std::wstring(s); };
    // 少しでもあれば0%、少しでも欠ければ100%とは書かない
    auto percent = [&](double v) { return v > 0 && v < 0.001 ? std::wstring(L"0.1%未満") : v < 1 && v > 0.999 ? std::wstring(L"99.9%超") : number(v * 100, 1) + L"%"; };
    auto size = [](Size s) { return std::to_wstring(s.w) + L" × " + std::to_wstring(s.h); };
    static const wchar_t* turns[] = {L"", L"", L"左右反転", L"180°回転", L"上下反転", L"左右反転と回転", L"右へ90°回転", L"左右反転と回転", L"左へ90°回転"};
    std::wstring s = L"【実測】\n形式：" + i.format + L"、" + FileSize(i.bytes) +
        L"\n大きさ：" + size(i.size) + L"（" + number((double)i.size.w * i.size.h / 1048576, 2) + L"MP）" +
        L"\n向き：" + (i.orientation == 1 ? std::wstring(L"補正なし") : std::wstring(turns[i.orientation]) + L"の指定あり（大きさは反映後）") +
        L"\n色：" + (i.profile.empty() ? L"ICCなし（sRGBとみなす）" : L"ICCあり（" + i.profile + L"）") + L"\n透過：";
    if (!i.alpha) s += L"なし";
    else if (i.clear == 0 && i.partial == 0) s += L"透過の情報はあるが、すべて不透明";
    else {
        s += L"透明 " + percent(i.clear) + L"、半透明 " + percent(i.partial);
        if (!i.drawn.w) s += L"\n絵のある範囲：なし（すべて透明）";
        else {
            s += L"\n絵のある範囲：" + size(i.drawn) + L"（透明な余白を除く）";
            std::wstring edges;
            const wchar_t* names[] = {L"上", L"下", L"左", L"右"};
            for (int k = 0; k < 4; ++k) if (i.touches[k]) edges += (edges.empty() ? L"" : L"・") + std::wstring(names[k]);
            if (!edges.empty()) s += L"\n画像の端に接する所：" + edges + L"（切れていないか確認）";
        }
    }
    return s + L"\n\n【等倍で確認】\n" + Uses()[use].points + L"\n\n【未測定】\n圧縮による劣化、顔や部位の大きさ、色被り、白飛び";
}
