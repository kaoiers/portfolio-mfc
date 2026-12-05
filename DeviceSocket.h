#pragma once

#include <afxwin.h>
#include <afxsock.h>

class MonitorDialog;

// MFC 소켓 알림을 다이얼로그에 전달한다. 다이얼로그가 연결 상태와 화면을 함께 관리한다.
class DeviceSocket final : public CAsyncSocket {
public:
    explicit DeviceSocket(MonitorDialog& dialog);
    void OnConnect(int error) override;
    void OnReceive(int error) override;
    void OnSend(int error) override;
    void OnClose(int error) override;

private:
    MonitorDialog& dialog_;
};
