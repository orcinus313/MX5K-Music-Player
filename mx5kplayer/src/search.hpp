#pragma once
// Comparing text the way one looks for it: without regard to case, accents, hiragana or
// katakana, and full or half width.
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

inline std::vector<char32_t> codePoints(const std::string& text) {
    std::vector<char32_t> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t size = lead < 0x80 ? 1 : lead >> 5 == 6 ? 2 : lead >> 4 == 14 ? 3 : lead >> 3 == 30 ? 4 : 1;
        char32_t c = size == 1 ? lead : lead & (0x7f >> size);
        for (std::size_t k = 1; k < size && i + k < text.size(); ++k) c = c << 6 | (text[i + k] & 0x3f);
        out.push_back(c);
        i += size;
    }
    return out;
}

inline std::u32string foldText(const std::string& text) {
    static constexpr char32_t half[] = U"。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン゙゚";
    static constexpr char latin[] = "aaaaaaaceeeeiiiidnoooooxouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
    std::u32string out;
    for (char32_t c : codePoints(text)) {
        if (c >= 0xff61 && c <= 0xff9f) c = half[c - 0xff61];
        if (c >= 0xff01 && c <= 0xff5e) c -= 0xfee0;
        if (c >= 0x3041 && c <= 0x3096) c += 0x60;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c >= 0xc0 && c <= 0xff) c = latin[c - 0xc0];
        if (c == 0x3000 || c == 0xa0) c = ' ';
        if (c == 0x3099 || c == 0x309a || c == 0x309b || c == 0x309c) {  // A voicing mark of its own.
            const bool voiced = c == 0x3099 || c == 0x309b;
            const char32_t last = out.empty() ? 0 : out.back();
            if (last >= 0x30cf && last <= 0x30db && (last - 0x30cf) % 3 == 0) out.back() += voiced ? 1 : 2;
            else if (voiced && ((last >= 0x30ab && last <= 0x30c1 && last % 2) || last == 0x30c4 || last == 0x30c6 || last == 0x30c8)) ++out.back();
            else if (voiced && last == 0x30a6) out.back() = 0x30f4;
            continue;
        }
        out += c;
    }
    return out;
}

// The words of a query, all of which have to be found.
inline std::vector<std::u32string> searchWords(const std::string& query) {
    std::vector<std::u32string> words(1);
    for (const char32_t c : foldText(query)) {
        if (c != ' ') words.back() += c;
        else if (!words.back().empty()) words.emplace_back();
    }
    if (words.back().empty()) words.pop_back();
    return words;
}

// File names in the order people count: 2 comes before 10.
inline bool fileNameBefore(const std::string& a, const std::string& b) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::size_t i = 0, k = 0;
    while (i < a.size() && k < b.size()) {
        if (digit(a[i]) && digit(b[k])) {
            while (i < a.size() && a[i] == '0') ++i;
            while (k < b.size() && b[k] == '0') ++k;
            const auto from = i, start = k;
            while (i < a.size() && digit(a[i])) ++i;
            while (k < b.size() && digit(b[k])) ++k;
            if (i - from != k - start) return i - from < k - start;
            const int order = a.compare(from, i - from, b, start, k - start);
            if (order) return order < 0;
            continue;
        }
        const auto lower = [](char c) { return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c); };
        if (lower(a[i]) != lower(b[k])) return lower(a[i]) < lower(b[k]);
        ++i;
        ++k;
    }
    if (i < a.size() || k < b.size()) return i == a.size();
    return a < b;
}
