// NASから届くJSONを読む。文字列はUTF-16のまま、数値はdoubleで持つ。
#pragma once
#include <cmath>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    double number = 0;   // Boolでは0か1
    std::wstring text;
    std::vector<Json> items;
    std::vector<std::pair<std::wstring, Json>> fields;

    explicit operator bool() const { return type != Null; }
    const Json& operator[](const wchar_t* key) const {   // なければNull
        static const Json none;
        for (const auto& f : fields) if (f.first == key) return f.second;
        return none;
    }
};

// 形が違えばfalse。outは途中まで書き換わる。
inline bool ReadJson(const std::wstring& s, Json& out) {
    struct Reader {
        const std::wstring& s;
        size_t i = 0;
        void skip() { while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\r' || s[i] == L'\n')) ++i; }
        bool take(wchar_t c) { skip(); return i < s.size() && s[i] == c && ++i; }
        bool word(const wchar_t* w) { const size_t n = wcslen(w); return !s.compare(i, n, w) && (i += n); }
        bool string(std::wstring& t) {
            if (!take(L'"')) return false;
            for (; i < s.size() && s[i] != L'"'; ++i) {
                if (s[i] != L'\\') { t += s[i]; continue; }
                if (++i >= s.size()) return false;
                if (s[i] == L'u') {
                    if (i + 4 >= s.size()) return false;
                    t += (wchar_t)wcstoul(s.substr(i + 1, 4).c_str(), nullptr, 16);
                    i += 4;
                } else t += s[i] == L'n' ? L'\n' : s[i] == L't' ? L'\t' : s[i] == L'r' ? L'\r' : s[i] == L'b' || s[i] == L'f' ? L' ' : s[i];
            }
            return i < s.size() && ++i;
        }
        bool value(Json& v, int depth) {
            skip();
            if (i >= s.size() || depth > 32) return false;
            if (s[i] == L'"') { v.type = Json::String; return string(v.text); }
            if (take(L'{')) {
                v.type = Json::Object;
                if (take(L'}')) return true;
                do {
                    std::pair<std::wstring, Json> f;
                    if (!string(f.first) || !take(L':') || !value(f.second, depth + 1)) return false;
                    v.fields.push_back(std::move(f));
                } while (take(L','));
                return take(L'}');
            }
            if (take(L'[')) {
                v.type = Json::Array;
                if (take(L']')) return true;
                do {
                    Json item;
                    if (!value(item, depth + 1)) return false;
                    v.items.push_back(std::move(item));
                } while (take(L','));
                return take(L']');
            }
            if (word(L"null")) return true;
            if (word(L"true")) { v.type = Json::Bool; v.number = 1; return true; }
            if (word(L"false")) { v.type = Json::Bool; return true; }
            const size_t start = i;
            while (i < s.size() && ((s[i] >= L'0' && s[i] <= L'9') || (s[i] && wcschr(L"+-.eE", s[i])))) ++i;
            if (i == start) return false;
            wchar_t* end = nullptr;
            const std::wstring digits = s.substr(start, i - start);
            v.type = Json::Number;
            v.number = wcstod(digits.c_str(), &end);
            return !*end && std::isfinite(v.number);
        }
    } reader{s};
    out = Json();
    if (!reader.value(out, 0)) return false;
    reader.skip();
    return reader.i == s.size();
}
