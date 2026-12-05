#include "MonitorDialog.h"
#include "Protocol.h"
#include "resource.h"
#include <algorithm>
#include <sstream>
#include <cwchar>
#include <utility>
#include <cmath>

namespace {
constexpr UINT_PTR HealthTimer = 1;
constexpr ULONGLONG TimeoutMs = 3000;
constexpr int LogLimit = 200;
}

MonitorDialog::MonitorDialog() : CDialog(IDD_MONITOR), socket_(*this) {}

void MonitorDialog::Connected(int error) {
    if (state_ != State::Connecting) return;
    if (error != 0) {
        Fail(L"Connect failed", error);
        return;
    }
    state_ = State::Connected;
    lastData_ = GetTickCount64();
    RefreshControls();
    Log(L"Info", L"Connection established.");
}

void MonitorDialog::Read(int error) {
    if (state_ != State::Connected) return;
    if (error != 0) {
        Fail(L"Receive failed", error);
        return;
    }
    // FD_READ 알림마다 한 블록만 읽어 다른 UI 메시지도 처리할 수 있게 한다.
    char bytes[4096];
    const int count = socket_.Receive(bytes, sizeof(bytes));
    if (count == SOCKET_ERROR) {
        const int code = CAsyncSocket::GetLastError();
        if (code != WSAEWOULDBLOCK) Fail(L"Receive failed", code);
        return;
    }
    if (count == 0) {
        Disconnect(L"Warning", L"Peer closed the connection.");
        return;
    }
    bool valid = true;
    const bool framed = lines_.Append({bytes, static_cast<size_t>(count)},
        [&](const std::string& line) { if (valid) valid = ProcessLine(line); });
    if (!framed || !valid) Disconnect(L"Error", L"Invalid simulator response.");
}

void MonitorDialog::Flush(int error) {
    if (state_ != State::Connected) return;
    if (error != 0) {
        Fail(L"Send failed", error);
        return;
    }
    while (!outgoing_.empty()) {
        const int sent = socket_.Send(outgoing_.data(), static_cast<int>(outgoing_.size()));
        if (sent == SOCKET_ERROR) {
            const int code = CAsyncSocket::GetLastError();
            if (code != WSAEWOULDBLOCK) Fail(L"Send failed", code);
            return;
        }
        if (sent == 0) {
            Disconnect(L"Error", L"Socket closed during send.");
            return;
        }
        outgoing_.erase(0, sent);
    }
}

void MonitorDialog::PeerClosed(int error) {
    if (state_ == State::Disconnected) return;
    if (error != 0) Fail(L"Connection closed", error);
    else Disconnect(L"Warning", L"Peer closed the connection.");
}

BOOL MonitorDialog::OnInitDialog() {
    CDialog::OnInitDialog();
    chart_.SubclassDlgItem(IDC_CHART, this);
    log_.SubclassDlgItem(IDC_LOG, this);
    log_.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    CRect listBounds;
    log_.GetClientRect(&listBounds);
    const int width = listBounds.Width();
    log_.InsertColumn(0, L"Time", LVCFMT_LEFT, width * 17 / 100);
    log_.InsertColumn(1, L"Level", LVCFMT_LEFT, width * 15 / 100);
    log_.InsertColumn(2, L"Message", LVCFMT_LEFT, width * 64 / 100);
    SetDlgItemText(IDC_HOST, L"127.0.0.1");
    SetDlgItemInt(IDC_PORT, DefaultPort, FALSE);
    SetDlgItemInt(IDC_TARGET, 1200, FALSE);
    RefreshControls();
    if (SetTimer(HealthTimer, 200, nullptr) == 0) {
        GetDlgItem(IDC_CONNECT)->EnableWindow(FALSE);
        Log(L"Error", L"Could not initialize the connection timer.");
    }
    return TRUE;
}

void MonitorDialog::OnOK() {}

void MonitorDialog::OnToggleConnection() {
    if (state_ != State::Disconnected) {
        Disconnect(L"Info", L"Disconnected.");
        return;
    }
    CString host;
    GetDlgItemText(IDC_HOST, host);
    host.Trim();
    BOOL valid = FALSE;
    const UINT port = GetDlgItemInt(IDC_PORT, &valid, FALSE);
    // DNS 조회로 UI 스레드가 대기하지 않도록 IPv4 주소만 받는다.
    SOCKADDR_IN address{};
    address.sin_family = AF_INET;
    int parts[4]{};
    wchar_t extra{};
    if (swscanf_s(host.GetString(), L"%d.%d.%d.%d%c", &parts[0], &parts[1],
                  &parts[2], &parts[3], &extra, 1u) != 4 ||
        std::any_of(parts, parts + 4, [](int n) { return n < 0 || n > 255; }) ||
        !valid || port == 0 || port > 65535) {
        Log(L"Warning", L"Enter an IPv4 address and a port from 1 to 65535.");
        return;
    }
    CString canonical;
    canonical.Format(L"%d.%d.%d.%d", parts[0], parts[1], parts[2], parts[3]);
    if (canonical != host) {
        Log(L"Warning", L"Enter an IPv4 address in dotted decimal notation.");
        return;
    }
    address.sin_addr.s_addr = htonl((static_cast<ULONG>(parts[0]) << 24) |
        (static_cast<ULONG>(parts[1]) << 16) | (static_cast<ULONG>(parts[2]) << 8) |
        static_cast<ULONG>(parts[3]));
    address.sin_port = htons(static_cast<u_short>(port));
    state_ = State::Connecting;
    lastData_ = GetTickCount64();
    RefreshControls();
    if (!socket_.Create()) {
        Fail(L"Socket creation failed", CAsyncSocket::GetLastError());
    } else if (socket_.Connect(reinterpret_cast<const SOCKADDR*>(&address), sizeof(address))) {
        Connected(0);
    } else {
        const int code = CAsyncSocket::GetLastError();
        if (code != WSAEWOULDBLOCK) Fail(L"Connect failed", code);
    }
}

void MonitorDialog::OnStart() {
    BOOL valid = FALSE;
    const UINT rpm = GetDlgItemInt(IDC_TARGET, &valid, FALSE);
    if (!valid || rpm == 0 || rpm > MaxRpm) {
        Log(L"Warning", L"Target speed must be between 1 and 3000 RPM.");
        return;
    }
    SendCommand("START " + std::to_string(rpm) + "\n", "OK START");
}

void MonitorDialog::OnStop() { SendCommand("STOP\n", "OK STOP"); }

void MonitorDialog::OnTimer(UINT_PTR timer) {
    if (timer != HealthTimer || state_ == State::Disconnected) return;
    const auto now = GetTickCount64();
    if (now - lastData_ > TimeoutMs) {
        Disconnect(L"Error", state_ == State::Connecting ?
            L"Connection timed out." : L"Telemetry timed out.");
    } else if (!expectedReply_.empty() && now - commandTime_ > TimeoutMs) {
        Disconnect(L"Error", L"Command response timed out.");
    }
}

void MonitorDialog::OnDestroy() {
    KillTimer(HealthTimer);
    state_ = State::Disconnected;
    socket_.Close();
    CDialog::OnDestroy();
}

void MonitorDialog::SendCommand(std::string command, std::string expectedReply) {
    if (state_ != State::Connected || !expectedReply_.empty()) return;
    outgoing_ = std::move(command);
    expectedReply_ = std::move(expectedReply);
    commandTime_ = GetTickCount64();
    RefreshControls();
    Log(L"Info", expectedReply_ == "OK START" ? L"Start requested." : L"Stop requested.");
    Flush(0);
}

bool MonitorDialog::ProcessLine(const std::string& line) {
    if (line == "OK START" || line == "OK STOP" || line == "ERR INVALID_COMMAND") {
        if (expectedReply_.empty() ||
            (line != expectedReply_ && line != "ERR INVALID_COMMAND")) return false;
        expectedReply_.clear();
        RefreshControls();
        if (line == "OK START") Log(L"Info", L"Start accepted.");
        else if (line == "OK STOP") Log(L"Info", L"Stop accepted.");
        else Log(L"Warning", L"Simulator rejected the command.");
        return true;
    }
    std::istringstream input(line);
    std::string type;
    std::string extra;
    int rpm = 0;
    int running = 0;
    double temperature = 0;
    double vibration = 0;
    if (!(input >> type >> rpm >> temperature >> vibration >> running) ||
        type != "DATA" || (input >> extra) || rpm < 0 || rpm > MaxRpm ||
        !std::isfinite(temperature) || !std::isfinite(vibration) || vibration < 0 ||
        (running != 0 && running != 1)) return false;

    // 유효한 상태 샘플을 받은 경우에만 타임아웃 기준과 표시 값을 갱신한다.
    lastData_ = GetTickCount64();
    CString value;
    value.Format(L"%d RPM", rpm);
    SetDlgItemText(IDC_SPEED, value);
    value.Format(L"%.1f \u00b0C", temperature);
    SetDlgItemText(IDC_TEMP, value);
    value.Format(L"%.2f mm/s", vibration);
    SetDlgItemText(IDC_VIBRATION, value);
    SetDlgItemText(IDC_STATE, running ? L"Running" : rpm > 0 ? L"Stopping" : L"Stopped");
    chart_.Add(rpm);
    return true;
}

void MonitorDialog::RefreshControls() {
    const bool disconnected = state_ == State::Disconnected;
    const bool ready = state_ == State::Connected && expectedReply_.empty();
    GetDlgItem(IDC_HOST)->EnableWindow(disconnected);
    GetDlgItem(IDC_PORT)->EnableWindow(disconnected);
    GetDlgItem(IDC_START)->EnableWindow(ready);
    GetDlgItem(IDC_STOP)->EnableWindow(ready);
    SetDlgItemText(IDC_CONNECT, disconnected ? L"Connect" :
        state_ == State::Connecting ? L"Cancel" : L"Disconnect");
    SetDlgItemText(IDC_STATUS, disconnected ? L"Disconnected" :
        state_ == State::Connecting ? L"Connecting..." : L"Connected");
}

void MonitorDialog::Disconnect(LPCWSTR level, LPCWSTR message) {
    state_ = State::Disconnected;
    socket_.Close();
    lines_.Clear();
    outgoing_.clear();
    expectedReply_.clear();
    RefreshControls();
    for (int field : {IDC_SPEED, IDC_STATE, IDC_TEMP, IDC_VIBRATION}) SetDlgItemText(field, L"-");
    chart_.Clear();
    Log(level, message);
}

void MonitorDialog::Fail(LPCWSTR operation, int error) {
    CString message;
    message.Format(L"%s (Winsock %d)", operation, error);
    Disconnect(L"Error", message);
}

void MonitorDialog::Log(LPCWSTR level, LPCWSTR message) {
    if (log_.GetItemCount() == LogLimit) log_.DeleteItem(0);
    const CString time = CTime::GetCurrentTime().Format(L"%H:%M:%S");
    const int row = log_.InsertItem(log_.GetItemCount(), time);
    if (row < 0) return;
    log_.SetItemText(row, 1, level);
    log_.SetItemText(row, 2, message);
    log_.EnsureVisible(row, FALSE);
}

// 리소스의 버튼 ID와 Windows 메시지를 각 처리 함수에 연결한다.
BEGIN_MESSAGE_MAP(MonitorDialog, CDialog)
    ON_BN_CLICKED(IDC_CONNECT, &MonitorDialog::OnToggleConnection)
    ON_BN_CLICKED(IDC_START, &MonitorDialog::OnStart)
    ON_BN_CLICKED(IDC_STOP, &MonitorDialog::OnStop)
    ON_WM_TIMER()
    ON_WM_DESTROY()
END_MESSAGE_MAP()
