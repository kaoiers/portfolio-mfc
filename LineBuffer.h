#pragma once

#include <string>
#include <string_view>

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
