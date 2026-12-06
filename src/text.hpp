#pragma once

#include <charconv>
#include <string>
#include <string_view>

namespace ap {
inline std::string_view trim(std::string_view text, std::string_view chars = " \t\r\n") {
    const auto first = text.find_first_not_of(chars);
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(chars) - first + 1);
}

inline std::string lower(std::string_view text) {
    std::string result(text);
    for (char& c : result) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return result;
}

inline bool control_character(unsigned char c) { return c < 32 || c == 127; }

// The whole text as one decimal number of type T.
template<class T> bool parse_number(std::string_view text, T& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}
}
