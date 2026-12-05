#include "SpeedChart.h"
#include "Protocol.h"

namespace {
constexpr size_t ChartSamples = 300;
}

void SpeedChart::Add(int rpm) {
    samples_.push_back(rpm);
    if (samples_.size() > ChartSamples) samples_.pop_front();
    Invalidate(FALSE);
}

void SpeedChart::Clear() {
    samples_.clear();
    Invalidate(FALSE);
}

void SpeedChart::DrawItem(LPDRAWITEMSTRUCT item) {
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
