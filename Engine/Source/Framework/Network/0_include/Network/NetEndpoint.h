#pragma once

#include "Core/Api.h"
#include "Network/NetBackends.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ya
{

/// A connection address: "tcp://host:port" / "udp://host:port" / "ws://host:port", or the bare "host:port"
/// with an explicit default kind. Flat by design: it is a value, not a handle.
struct YA_NETWORK_API FNetEndpoint
{
    EConnectionKind kind = EConnectionKind::Tcp;
    std::string     host;
    uint16_t        port = 0;

    FNetEndpoint() = default;
    FNetEndpoint(EConnectionKind inKind, std::string inHost, uint16_t inPort);

    /// The loopback form of the control channel and of local tests.
    [[nodiscard]] static FNetEndpoint loopback(EConnectionKind kind, uint16_t port);

    /// nullptr when the text is not an endpoint this module understands (missing host, non-numeric or
    /// out-of-range port, unknown scheme).
    [[nodiscard]] static std::optional<FNetEndpoint> parse(std::string_view text,
                                                           EConnectionKind defaultKind = EConnectionKind::Tcp);

    [[nodiscard]] bool valid() const { return !host.empty() && port != 0; }
    /// "tcp://host:port" -- the form parse() accepts, so a value survives a round trip through text.
    [[nodiscard]] std::string toString() const;
};

} // namespace ya
