#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <charconv>

inline constexpr int DefaultPort = 9000;
inline constexpr int MaxRpm = 3000;

// TCP 수신 한 번에 줄의 일부만 들어오거나 여러 줄이 같이 들어올 수 있다.
// 미완성 줄은 다음 recv까지 보관한다. 최대 길이는 줄바꿈 전 128바이트다.
class LineBuffer {
public:
    // 완성된 줄마다 콜백을 호출하며, 길이 제한을 넘기면 호출자가 연결을 닫을 수 있게 false를 반환한다.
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

// 숫자 뒤에 남는 문자와 허용 범위를 벗어난 값은 오류로 처리한다.
inline bool ParseNumber(std::string_view value, int min, int max, int& result) {
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size()
        && result >= min && result <= max;
}
