#include "DeviceSocket.h"
#include "MonitorDialog.h"

DeviceSocket::DeviceSocket(MonitorDialog& dialog) : dialog_(dialog) {}

void DeviceSocket::OnConnect(int error) { dialog_.Connected(error); }
void DeviceSocket::OnReceive(int error) { dialog_.Read(error); }
void DeviceSocket::OnSend(int error) { dialog_.Flush(error); }
void DeviceSocket::OnClose(int error) { dialog_.PeerClosed(error); }
