#pragma once
#include <string_view>
#include <charconv>

inline constexpr int DefaultPort = 9000;
inline constexpr int MaxRpm = 3000;

// 숫자 뒤에 남는 문자와 허용 범위를 벗어난 값은 오류로 처리한다.
inline bool ParseNumber(std::string_view value, int min, int max, int& result) {
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size()
        && result >= min && result <= max;
}
