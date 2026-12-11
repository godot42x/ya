#include "Network/NetBackends.h"

namespace ya
{

// The file list is the switch and these assertions are its answer: TcpAsioConnection.cpp carries Tcp, and no TU
// carries the other two. When a second backend lands, the assertion and the answer change together.
static_assert(hasConnection(EConnectionKind::Tcp),
              "TcpAsioConnection.cpp is compiled, so hasConnection(Tcp) must hold");
static_assert(!hasConnection(EConnectionKind::Udp) && !hasConnection(EConnectionKind::WebSocket),
              "no Udp or WebSocket backend TU exists in Network yet");

std::string_view connectionKindName(EConnectionKind kind)
{
    switch (kind) {
    case EConnectionKind::Tcp:       return "Tcp";
    case EConnectionKind::Udp:       return "Udp";
    case EConnectionKind::WebSocket: return "WebSocket";
    }
    return "Unknown";
}

std::string_view missingConnectionReason(EConnectionKind kind)
{
    switch (kind) {
    case EConnectionKind::Tcp: return {};
    case EConnectionKind::Udp:
        return "this build carries no Udp connection backend (no consumer yet; Network has no Udp TU)";
    case EConnectionKind::WebSocket:
        return "this build carries no WebSocket connection backend: that backend is not written yet "
               "(browsers and the mini-game runtime reach it; Network has no such TU)";
    }
    return "this build carries no connection backend";
}

} // namespace ya
