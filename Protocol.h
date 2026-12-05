#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <charconv>

inline constexpr int DefaultPort = 9000;
inline constexpr int MaxRpm = 3000;

// TCP may split a line over multiple reads or combine several lines.
class LineBuffer {
public:
    template<class Consumer>
    bool Append(std::string_view bytes, Consumer consume) {
        for (char byte : bytes) {
            if (byte == '\n') {
                consume(line_);
                line_.clear();
            } else {
                if (line_.size() == 128) return false;
                line_.push_back(byte);
            }
        }
        return true;
    }

    void Clear() { line_.clear(); }

private:
    std::string line_;
};

inline bool ParseNumber(std::string_view value, int min, int max, int& result) {
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size()
        && result >= min && result <= max;
}
