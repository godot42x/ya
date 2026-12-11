#include "Network/NetEndpoint.h"

#include <charconv>
#include <system_error>
#include <utility>

namespace ya
{
namespace
{

std::string_view schemeOf(EConnectionKind kind)
{
    switch (kind) {
    case EConnectionKind::Tcp:       return "tcp";
    case EConnectionKind::Udp:       return "udp";
    case EConnectionKind::WebSocket: return "ws";
    }
    return "tcp";
}

std::optional<EConnectionKind> kindOfScheme(std::string_view scheme)
{
    if (scheme == "tcp") return EConnectionKind::Tcp;
    if (scheme == "udp") return EConnectionKind::Udp;
    if (scheme == "ws" || scheme == "websocket") return EConnectionKind::WebSocket;
    return std::nullopt;
}

bool parsePort(std::string_view text, uint16_t& out)
{
    if (text.empty() || text.size() > 5) return false;
    uint32_t   value  = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return false;
    if (value == 0 || value > 65535) return false;
    out = static_cast<uint16_t>(value);
    return true;
}

} // namespace

FNetEndpoint::FNetEndpoint(EConnectionKind inKind, std::string inHost, uint16_t inPort)
    : kind(inKind),
      host(std::move(inHost)),
      port(inPort)
{
}

FNetEndpoint FNetEndpoint::loopback(EConnectionKind kind, uint16_t port)
{
    return FNetEndpoint(kind, "127.0.0.1", port);
}

std::optional<FNetEndpoint> FNetEndpoint::parse(std::string_view text, EConnectionKind defaultKind)
{
    EConnectionKind kind      = defaultKind;
    const size_t    schemeEnd = text.find("://");
    if (schemeEnd != std::string_view::npos) {
        const auto parsed = kindOfScheme(text.substr(0, schemeEnd));
        if (!parsed) return std::nullopt;
        kind = *parsed;
        text.remove_prefix(schemeEnd + 3);
    }

    const size_t colon = text.rfind(':');
    if (colon == std::string_view::npos) return std::nullopt;

    const std::string_view host = text.substr(0, colon);
    if (host.empty()) return std::nullopt;
    for (const char c : host) {
        if (c == '/' || c == '@' || c == ' ' || c == ':') return std::nullopt;
    }

    uint16_t port = 0;
    if (!parsePort(text.substr(colon + 1), port)) return std::nullopt;

    return FNetEndpoint(kind, std::string(host), port);
}

std::string FNetEndpoint::toString() const
{
    std::string text;
    text.reserve(host.size() + 16);
    text.append(schemeOf(kind));
    text.append("://");
    text.append(host);
    text.push_back(':');
    text.append(std::to_string(port));
    return text;
}

} // namespace ya
