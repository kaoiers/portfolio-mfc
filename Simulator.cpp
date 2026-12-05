// Windows에서는 Winsock을 사용하고, Linux에서도 같은 시뮬레이터를 빌드할 수 있다.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
constexpr Socket InvalidSocket = INVALID_SOCKET;
void Close(Socket socket) { closesocket(socket); }
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <unistd.h>
#include <csignal>
using Socket = int;
constexpr Socket InvalidSocket = -1;
void Close(Socket socket) { close(socket); }
#endif
#include "LineBuffer.h"
#include "Protocol.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// send는 일부 바이트만 보낼 수 있으므로 줄 전체가 전송될 때까지 남은 부분을 보낸다.
bool SendLine(Socket peer, std::string_view text) {
    while (!text.empty()) {
        const auto sent = send(peer, text.data(), static_cast<int>(text.size()), 0);
        if (sent <= 0) return false;
        text.remove_prefix(static_cast<size_t>(sent));
    }
    return true;
}

// 클라이언트 연결마다 모터 상태를 새로 만들고 연결이 끝날 때까지 명령을 처리한다.
void Serve(Socket peer) {
#ifdef _WIN32
    const DWORD sendTimeout = 1000;
#else
    const timeval sendTimeout{1, 0};
#endif
    // 상대가 수신하지 않는 경우 송신이 무기한 대기하지 않도록 제한한다.
    if (setsockopt(peer, SOL_SOCKET, SO_SNDTIMEO,
                   reinterpret_cast<const char*>(&sendTimeout), sizeof(sendTimeout)) != 0) return;

    LineBuffer lines;
    int target = 0;
    bool running = false;
    double speed = 0;
    double temperature = 24.0;
    auto last = Clock::now();
    auto next = last;
    for (;;) {
        // 짧은 시간 동안 명령 수신을 기다린다. 명령이 없어도 아래 상태 전송을 실행한다.
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(peer, &readable);
        timeval wait{0, 50000};
#ifdef _WIN32
        const int ready = select(0, &readable, nullptr, nullptr, &wait);
#else
        const int ready = select(peer + 1, &readable, nullptr, nullptr, &wait);
#endif
        if (ready < 0) return;
        if (ready > 0) {
            char bytes[512];
            const auto count = recv(peer, bytes, sizeof(bytes), 0);
            if (count <= 0) return;
            bool writable = true;
            const bool valid = lines.Append({bytes, static_cast<size_t>(count)},
                [&](const std::string& command) {
                    if (!writable) return;
                    int requested = 0;
                    // STOP은 목표 속도를 0으로 바꾸고, 실제 시뮬레이션 속도는 아래에서 감속한다.
                    if (command == "STOP") {
                        running = false;
                        target = 0;
                        writable = SendLine(peer, "OK STOP\n");
                    } else if (command.compare(0, 6, "START ") == 0 &&
                               ParseNumber(std::string_view(command).substr(6), 1, MaxRpm, requested)) {
                        target = requested;
                        running = true;
                        writable = SendLine(peer, "OK START\n");
                    } else {
                        writable = SendLine(peer, "ERR INVALID_COMMAND\n");
                    }
                });
            if (!valid || !writable) return;
        }

        const auto now = Clock::now();
        if (now < next) continue;
        // 실제 경과 시간을 사용해 현재 속도와 온도가 목표값에 점진적으로 접근하게 한다.
        // 온도와 진동은 시연을 위한 계산값이다.
        const double seconds = std::chrono::duration<double>(now - last).count();
        speed += (target - speed) * (1.0 - std::exp(-seconds / 0.8));
        temperature += (24.0 + speed / 75.0 - temperature) * (1.0 - std::exp(-seconds / 5.0));
        char status[128];
        std::snprintf(status, sizeof(status), "DATA %d %.1f %.2f %d\n",
                      static_cast<int>(std::lround(speed)), temperature, speed / 4300.0, running);
        if (!SendLine(peer, status)) return;
        last = now;
        // 다음 샘플을 예약한다. 지연된 경우 밀린 샘플을 한꺼번에 보내지 않는다.
        next = now + 100ms;
    }
}

int Listen() {
    // 루프백 주소에 바인딩해 같은 PC에서만 시뮬레이터에 연결하도록 한다.
    const Socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == InvalidSocket) return 1;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(DefaultPort);
#ifndef _WIN32
    const int reuseAddress = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuseAddress, sizeof(reuseAddress));
#endif
    if (bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(listener, 1) != 0) {
        std::cerr << "Cannot listen on 127.0.0.1:" << DefaultPort << '\n';
        Close(listener);
        return 1;
    }
    std::cout << "Simulator listening on 127.0.0.1:" << DefaultPort << std::endl;
    for (;;) {
        const Socket peer = accept(listener, nullptr, nullptr);
        if (peer == InvalidSocket) break;
        // 한 클라이언트가 종료되면 다음 접속을 기다린다.
        Serve(peer);
        Close(peer);
    }
    Close(listener);
    return 1;
}

int main() {
#ifdef _WIN32
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
    const int result = Listen();
    WSACleanup();
    return result;
#else
    std::signal(SIGPIPE, SIG_IGN);
    return Listen();
#endif
}
