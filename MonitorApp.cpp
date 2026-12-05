#include "MonitorApp.h"
#include "MonitorDialog.h"

namespace {
MonitorApp app;
}

BOOL MonitorApp::InitInstance() {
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
