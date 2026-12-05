#pragma once

#include <afxwin.h>

// 공용 컨트롤과 MFC 소켓을 초기화한 뒤 메인 다이얼로그를 모달로 실행한다.
class MonitorApp final : public CWinApp {
    BOOL InitInstance() override;
};
