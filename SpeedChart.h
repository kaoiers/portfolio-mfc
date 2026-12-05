#pragma once

#include <afxwin.h>
#include <deque>

// 최근 RPM 샘플을 보관하고, 리소스에 배치된 Static 컨트롤에 그래프를 그린다.
class SpeedChart final : public CStatic {
public:
    void Add(int rpm);

    void Clear();

    // SS_OWNERDRAW 컨트롤을 다시 칠할 때 MFC가 호출한다.
    void DrawItem(LPDRAWITEMSTRUCT item) override;

private:
    std::deque<int> samples_;
};
