#pragma once

#include <afxwin.h>
#include <afxcmn.h>
#include "DeviceSocket.h"
#include "LineBuffer.h"
#include "SpeedChart.h"

// 리소스 컨트롤, TCP 세션 상태, 이벤트 로그를 관리하는 메인 다이얼로그다.
class MonitorDialog final : public CDialog {
public:
    MonitorDialog();

    // 즉시 연결되거나 비동기 연결 알림이 도착하면 이 경로에서 상태를 확정한다.
    void Connected(int error);

    // 수신 바이트를 프로토콜 줄로 복원한 뒤 각 줄을 처리한다.
    void Read(int error);

    // 일부 바이트만 전송될 수 있으므로 전송한 만큼만 큐에서 제거한다.
    // WSAEWOULDBLOCK이면 남겨 둔 바이트를 다음 OnSend 알림에서 다시 보낸다.
    void Flush(int error);

    void PeerClosed(int error);

protected:
    // 리소스에서 생성된 컨트롤을 C++ 객체에 연결하고 기본값과 감시 타이머를 설정한다.
    BOOL OnInitDialog() override;

    // 입력란에서 Enter를 눌러도 모니터 창을 닫지 않는다.
    void OnOK() override;

    // 하나의 버튼으로 접속 시작, 접속 취소, 연결 종료를 처리한다.
    afx_msg void OnToggleConnection();

    afx_msg void OnStart();

    afx_msg void OnStop();

    // 연결과 텔레메트리는 마지막 연결 시도 또는 수신 시각을 기준으로 감시한다.
    // 명령 응답은 상태 데이터가 계속 들어오는 경우에도 별도 시각으로 감시한다.
    afx_msg void OnTimer(UINT_PTR timer);

    // 창을 닫는 도중 소켓 알림이 화면을 건드리지 않도록 먼저 연결 상태를 정리한다.
    afx_msg void OnDestroy();

    DECLARE_MESSAGE_MAP()

private:
    enum class State { Disconnected, Connecting, Connected };

    // 한 번에 명령 하나만 보내고, 응답이 올 때까지 제어 버튼을 잠근다.
    void SendCommand(std::string command, std::string expectedReply);

    // OK/ERR는 제어 명령의 응답이며 DATA는 별도 주기로 수신되는 상태 샘플이다.
    bool ProcessLine(const std::string& line);

    void RefreshControls();

    // 연결 종료 경로를 하나로 모은다. 새 연결에 이전 응답 일부가 섞이지 않도록
    // 수신 버퍼와 미전송 명령을 정리하고 화면 값도 초기화한다.
    void Disconnect(LPCWSTR level, LPCWSTR message);

    void Fail(LPCWSTR operation, int error);

    void Log(LPCWSTR level, LPCWSTR message);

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
