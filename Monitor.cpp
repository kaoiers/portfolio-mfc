#define NOMINMAX
#include <afxwin.h>
#include <afxcmn.h>
#include <afxsock.h>
#include "Protocol.h"
#include "resource.h"
#include <deque>
#include <sstream>
#include <cwchar>
#include <utility>
#include <cmath>

namespace {
constexpr UINT_PTR HealthTimer = 1;
constexpr ULONGLONG TimeoutMs = 3000;
constexpr size_t ChartSamples = 300;
constexpr int LogLimit = 200;

// 최근 RPM 샘플을 보관하고, 리소스에 배치된 Static 컨트롤에 그래프를 그린다.
class SpeedChart final : public CStatic {
public:
    void Add(int rpm) {
        samples_.push_back(rpm);
        if (samples_.size() > ChartSamples) samples_.pop_front();
        Invalidate(FALSE);
    }

    void Clear() {
        samples_.clear();
        Invalidate(FALSE);
    }

    // SS_OWNERDRAW 컨트롤을 다시 칠할 때 MFC가 호출한다.
    void DrawItem(LPDRAWITEMSTRUCT item) override {
        CDC* screen = CDC::FromHandle(item->hDC);
        const CRect bounds(item->rcItem);
        // 메모리 DC에서 그래프를 완성한 뒤 화면에 한 번에 복사해 깜빡임을 줄인다.
        CDC buffer;
        CBitmap bitmap;
        const bool buffered = buffer.CreateCompatibleDC(screen) &&
            bitmap.CreateCompatibleBitmap(screen, bounds.Width(), bounds.Height());
        CBitmap* previousBitmap = buffered ? buffer.SelectObject(&bitmap) : nullptr;
        CDC& dc = buffered ? buffer : *screen;
        dc.FillSolidRect(bounds, RGB(255, 255, 255));
        dc.SetBkMode(TRANSPARENT);
        auto* previousFont = dc.SelectObject(CFont::FromHandle(
            static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))));
        const int margin = MulDiv(40, dc.GetDeviceCaps(LOGPIXELSX), 96);
        CRect plot(bounds);
        plot.DeflateRect(margin, 15, 10, 20);
        CPen grid(PS_SOLID, 1, RGB(220, 226, 232));
        CPen line(PS_SOLID, 2, RGB(35, 91, 183));
        auto* previousPen = dc.SelectObject(&grid);
        for (int rpm = 0; rpm <= MaxRpm; rpm += 750) {
            const int y = plot.bottom - rpm * plot.Height() / MaxRpm;
            CString label;
            label.Format(L"%d", rpm);
            dc.TextOut(bounds.left + 2, y - 7, label);
            dc.MoveTo(plot.left, y);
            dc.LineTo(plot.right, y);
        }
        dc.MoveTo(plot.left, plot.top);
        dc.LineTo(plot.left, plot.bottom);
        dc.SelectObject(&line);
        for (size_t index = 0; index < samples_.size(); ++index) {
            const int x = plot.left + static_cast<int>(index) * plot.Width() / static_cast<int>(ChartSamples - 1);
            const int y = plot.bottom - samples_[index] * plot.Height() / MaxRpm;
            if (index == 0) dc.MoveTo(x, y);
            else dc.LineTo(x, y);
        }
        dc.TextOut(plot.left, plot.bottom + 3, L"Motor speed (RPM) / up to 300 samples");
        // 임시 GDI 객체가 소멸하기 전에 DC에 원래 객체를 다시 선택한다.
        dc.SelectObject(previousPen);
        dc.SelectObject(previousFont);
        if (buffered) {
            screen->BitBlt(bounds.left, bounds.top, bounds.Width(), bounds.Height(),
                           &buffer, bounds.left, bounds.top, SRCCOPY);
            buffer.SelectObject(previousBitmap);
        }
    }

private:
    std::deque<int> samples_;
};

class MonitorDialog;

// MFC 소켓 알림을 다이얼로그에 전달한다. 다이얼로그가 연결 상태와 화면을 함께 관리한다.
class DeviceSocket final : public CAsyncSocket {
public:
    explicit DeviceSocket(MonitorDialog& dialog) : dialog_(dialog) {}
    void OnConnect(int error) override;
    void OnReceive(int error) override;
    void OnSend(int error) override;
    void OnClose(int error) override;

private:
    MonitorDialog& dialog_;
};

// 리소스 컨트롤, TCP 세션 상태, 이벤트 로그를 관리하는 메인 다이얼로그다.
class MonitorDialog final : public CDialog {
public:
    MonitorDialog() : CDialog(IDD_MONITOR), socket_(*this) {}

    // 즉시 연결되거나 비동기 연결 알림이 도착하면 이 경로에서 상태를 확정한다.
    void Connected(int error) {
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

    // 수신 바이트를 프로토콜 줄로 복원한 뒤 각 줄을 처리한다.
    void Read(int error) {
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

    // 일부 바이트만 전송될 수 있으므로 전송한 만큼만 큐에서 제거한다.
    // WSAEWOULDBLOCK이면 남겨 둔 바이트를 다음 OnSend 알림에서 다시 보낸다.
    void Flush(int error) {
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

    void PeerClosed(int error) {
        if (state_ == State::Disconnected) return;
        if (error != 0) Fail(L"Connection closed", error);
        else Disconnect(L"Warning", L"Peer closed the connection.");
    }

protected:
    // 리소스에서 생성된 컨트롤을 C++ 객체에 연결하고 기본값과 감시 타이머를 설정한다.
    BOOL OnInitDialog() override {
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

    // 입력란에서 Enter를 눌러도 모니터 창을 닫지 않는다.
    void OnOK() override {}

    // 하나의 버튼으로 접속 시작, 접속 취소, 연결 종료를 처리한다.
    afx_msg void OnToggleConnection() {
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

    afx_msg void OnStart() {
        BOOL valid = FALSE;
        const UINT rpm = GetDlgItemInt(IDC_TARGET, &valid, FALSE);
        if (!valid || rpm == 0 || rpm > MaxRpm) {
            Log(L"Warning", L"Target speed must be between 1 and 3000 RPM.");
            return;
        }
        SendCommand("START " + std::to_string(rpm) + "\n", "OK START");
    }

    afx_msg void OnStop() { SendCommand("STOP\n", "OK STOP"); }

    // 연결과 텔레메트리는 마지막 연결 시도 또는 수신 시각을 기준으로 감시한다.
    // 명령 응답은 상태 데이터가 계속 들어오는 경우에도 별도 시각으로 감시한다.
    afx_msg void OnTimer(UINT_PTR timer) {
        if (timer != HealthTimer || state_ == State::Disconnected) return;
        const auto now = GetTickCount64();
        if (now - lastData_ > TimeoutMs) {
            Disconnect(L"Error", state_ == State::Connecting ?
                L"Connection timed out." : L"Telemetry timed out.");
        } else if (!expectedReply_.empty() && now - commandTime_ > TimeoutMs) {
            Disconnect(L"Error", L"Command response timed out.");
        }
    }

    // 창을 닫는 도중 소켓 알림이 화면을 건드리지 않도록 먼저 연결 상태를 정리한다.
    afx_msg void OnDestroy() {
        KillTimer(HealthTimer);
        state_ = State::Disconnected;
        socket_.Close();
        CDialog::OnDestroy();
    }

    DECLARE_MESSAGE_MAP()

private:
    enum class State { Disconnected, Connecting, Connected };

    // 한 번에 명령 하나만 보내고, 응답이 올 때까지 제어 버튼을 잠근다.
    void SendCommand(std::string command, std::string expectedReply) {
        if (state_ != State::Connected || !expectedReply_.empty()) return;
        outgoing_ = std::move(command);
        expectedReply_ = std::move(expectedReply);
        commandTime_ = GetTickCount64();
        RefreshControls();
        Log(L"Info", expectedReply_ == "OK START" ? L"Start requested." : L"Stop requested.");
        Flush(0);
    }

    // OK/ERR는 제어 명령의 응답이며 DATA는 별도 주기로 수신되는 상태 샘플이다.
    bool ProcessLine(const std::string& line) {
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

    void RefreshControls() {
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

    // 연결 종료 경로를 하나로 모은다. 새 연결에 이전 응답 일부가 섞이지 않도록
    // 수신 버퍼와 미전송 명령을 정리하고 화면 값도 초기화한다.
    void Disconnect(LPCWSTR level, LPCWSTR message) {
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

    void Fail(LPCWSTR operation, int error) {
        CString message;
        message.Format(L"%s (Winsock %d)", operation, error);
        Disconnect(L"Error", message);
    }

    void Log(LPCWSTR level, LPCWSTR message) {
        if (log_.GetItemCount() == LogLimit) log_.DeleteItem(0);
        const CString time = CTime::GetCurrentTime().Format(L"%H:%M:%S");
        const int row = log_.InsertItem(log_.GetItemCount(), time);
        if (row < 0) return;
        log_.SetItemText(row, 1, level);
        log_.SetItemText(row, 2, message);
        log_.EnsureVisible(row, FALSE);
    }

    DeviceSocket socket_;
    SpeedChart chart_;
    CListCtrl log_;
    State state_ = State::Disconnected;
    LineBuffer lines_;
    std::string outgoing_;
    std::string expectedReply_;
    ULONGLONG lastData_ = 0;
    ULONGLONG commandTime_ = 0;
};

// 리소스의 버튼 ID와 Windows 메시지를 각 처리 함수에 연결한다.
BEGIN_MESSAGE_MAP(MonitorDialog, CDialog)
    ON_BN_CLICKED(IDC_CONNECT, &MonitorDialog::OnToggleConnection)
    ON_BN_CLICKED(IDC_START, &MonitorDialog::OnStart)
    ON_BN_CLICKED(IDC_STOP, &MonitorDialog::OnStop)
    ON_WM_TIMER()
    ON_WM_DESTROY()
END_MESSAGE_MAP()

void DeviceSocket::OnConnect(int error) { dialog_.Connected(error); }
void DeviceSocket::OnReceive(int error) { dialog_.Read(error); }
void DeviceSocket::OnSend(int error) { dialog_.Flush(error); }
void DeviceSocket::OnClose(int error) { dialog_.PeerClosed(error); }

// 공용 컨트롤과 MFC 소켓을 초기화한 뒤 메인 다이얼로그를 모달로 실행한다.
class MonitorApp final : public CWinApp {
    BOOL InitInstance() override {
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES};
        InitCommonControlsEx(&controls);
        CWinApp::InitInstance();
        if (!AfxSocketInit()) {
            AfxMessageBox(L"Could not initialize Windows Sockets.");
            return FALSE;
        }
        MonitorDialog dialog;
        m_pMainWnd = &dialog;
        dialog.DoModal();
        m_pMainWnd = nullptr;
        return FALSE;
    }
};

MonitorApp app;
}
