#pragma once

#include "Core/Api.h"
#include "Network/NetBackends.h"
#include "Network/NetEndpoint.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

// No third-party header here, and none in NetEndpoint.h: the transport that needs one (asio today) lives in a
// single translation unit behind this interface. That is the property the automation channel is moved onto the
// seam to prove -- the layer that speaks JSON-RPC must not know what a socket library is.
namespace ya
{

/// One connection: a byte channel to a peer, or the listening side a server accepts peers on.
///
/// Two roles live in one interface because the underlying object is one object: a bound, listening socket is
/// not a different species from a connected one, and the channel this seam carries first (the automation
/// control server) is a listener. Splitting accept() into a second type would describe a difference that does
/// not exist.
///
/// Send/recv are byte oriented. A message-framed backend (WebSocket) reports that through kind() and delivers
/// one message's bytes per recv -- it does not silently become a stream.
///
/// Every call is blocking, and that is the whole threading story the seam knows: the caller owns the thread.
/// A host with no listener thread (a browser, a single-threaded frame loop) needs a non-blocking recv -- it is
/// not in this interface yet because no such host carries this channel; the frame-driven path lands with the
/// backend that needs it.
class YA_NETWORK_API IConnection
{
  public:
    virtual ~IConnection() = default;

    [[nodiscard]] virtual EConnectionKind kind() const = 0;

    /// Dial `endpoint`. False, with reason() set, when the peer refuses or the backend cannot.
    virtual bool connect(const FNetEndpoint& endpoint) = 0;

    /// Bind and listen on `endpoint`, server role. False, with reason() set, when the address is taken --
    /// the caller owns that failure, so it must be reported here rather than discovered by a client later.
    virtual bool listen(const FNetEndpoint& endpoint) = 0;

    /// Block until a peer arrives. nullptr once the listener is closed (or when it could not listen).
    [[nodiscard]] virtual std::unique_ptr<IConnection> accept() = 0;

    /// Write every byte. False, with reason() set, when the peer is gone.
    virtual bool send(std::span<const std::byte> data) = 0;

    /// Read at least one byte, blocking. `received` == 0 means the peer closed its side cleanly. False, with
    /// reason() set, means the connection failed.
    virtual bool recv(std::span<std::byte> buffer, size_t& received) = 0;

    virtual void close() = 0;
    [[nodiscard]] virtual bool isOpen() const = 0;

    /// The last failure, phrased for a log line. Empty when there is nothing to report.
    [[nodiscard]] virtual std::string_view reason() const = 0;
};

/// The connection for `kind`, or nullptr when this build does not carry one (missingConnectionReason says why).
[[nodiscard]] YA_NETWORK_API std::unique_ptr<IConnection> createConnection(EConnectionKind kind);

/// send() for text; the automation channel speaks line-delimited JSON, and every other protocol does the same
/// thing with a buffer it already owns.
inline bool sendText(IConnection& connection, std::string_view text)
{
    return connection.send(std::as_bytes(std::span(text.data(), text.size())));
}

} // namespace ya
