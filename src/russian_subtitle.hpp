#pragma once

#include <string>
#include <string_view>

namespace ap {

// Noviy Disk's in-level subtitle font uses its own byte positions for Cyrillic letters.
inline std::string russian_subtitle(std::u16string_view text) {
    constexpr std::string_view letters = "abcdefghijklmnopqrstuv\x88wx\x8c\x8dyz>\x8f\x90";
    static_assert(letters.size() == u'я' - u'а' + 1);
    std::string result;
    result.reserve(text.size());
    for (char16_t c : text) {
        if (c == u'ё') c = u'е';
        if (c >= u'а' && c <= u'я') result += letters[c - u'а'];
        else if (c == u':') result += '\x87';
        else result += static_cast<char>(c); // Spaces, punctuation and native ^highlight^ markers.
    }
    return result;
}

inline std::string localized(bool russian, const char* english, std::u16string_view translation) {
    return russian ? russian_subtitle(translation) : english;
}

} // namespace ap
