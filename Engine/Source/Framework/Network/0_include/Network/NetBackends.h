#pragma once

#include "Core/Api.h"

#include <cstdint>
#include <string_view>

namespace ya
{

/// The connection kinds the interface names. A kind existing is not the same fact as a backend existing:
/// hasConnection() answers the second one.
enum class EConnectionKind : uint8_t
{
    Tcp,
    Udp,
    WebSocket,
};

/// Whether this build carries a backend for `kind`.
///
/// A compile-time fact, not a registry: today TcpAsioConnection.cpp is the only backend TU and it is always
/// compiled, so Tcp holds and the other kinds do not. A second backend lands as a second TU beside it and this
/// answer changes with that file list -- the moment it does, a build switch (one macro per kind) replaces these
/// constants, and every caller that branches on a kind is an `if constexpr` site rather than a table lookup.
constexpr bool hasConnection(EConnectionKind kind)
{
    switch (kind)
    {
    case EConnectionKind::Tcp: return true;
    case EConnectionKind::Udp:
    case EConnectionKind::WebSocket: return false;
    }
    return false;
}

[[nodiscard]] YA_NETWORK_API std::string_view connectionKindName(EConnectionKind kind);

/// Why `kind` is absent from this build, phrased for a log line; empty when hasConnection(kind) holds.
[[nodiscard]] YA_NETWORK_API std::string_view missingConnectionReason(EConnectionKind kind);

} // namespace ya
