// The only translation unit in the engine allowed to include a socket library.
//
// Everything above this file talks to Network/IConnection.h: no asio type, no asio exception, no asio header.
// When a second backend arrives (WebSocket over a platform API, UDP over a socket) it lands in its own TU next
// to this one and IConnection stays the same interface.

#include "Network/IConnection.h"

#include <asio.hpp>

#include <string>
#include <utility>

namespace ya
{

static_assert(hasConnection(EConnectionKind::Tcp),
              "TcpAsioConnection.cpp carries the Tcp backend, so hasConnection(Tcp) must hold");

namespace
{

using tcp = asio::ip::tcp;

/// One asio connection, in whichever role it was opened: a peer socket, or the acceptor a server accepts on.
/// The two are one object because a listening socket is not a different species from a connected one.
class TcpAsioConnection final : public IConnection
{
  public:
    TcpAsioConnection() = default;

    explicit TcpAsioConnection(tcp::socket peer)
        : _socket(std::move(peer))
    {
    }

    ~TcpAsioConnection() override { close(); }

    [[nodiscard]] EConnectionKind kind() const override { return EConnectionKind::Tcp; }

    bool connect(const FNetEndpoint& endpoint) override
    {
        close();
        asio::error_code ec;

        // A name, not just a dotted quad: "localhost" resolves to both families on some hosts, and the
        // automation channel's default address is spelled by whoever launched the process.
        tcp::resolver resolver(_context);
        const auto    results = resolver.resolve(endpoint.host, std::to_string(endpoint.port), ec);
        if (ec) {
            _reason = "could not resolve " + endpoint.host + ": " + ec.message();
            return false;
        }

        asio::connect(_socket, results, ec);
        if (ec) {
            _reason = "could not connect to " + endpoint.toString() + ": " + ec.message();
            return false;
        }
        return true;
    }

    bool listen(const FNetEndpoint& endpoint) override
    {
        close();
        asio::error_code ec;

        _acceptor.open(tcp::v4(), ec);
        if (ec) {
            _reason = "could not open a listening socket: " + ec.message();
            return false;
        }

        // No reuse_address: two instances on one port is the thing worth refusing, and reuse semantics vary
        // per platform. A refused bind is reported here, before any reader exists to wonder about it.
        _acceptor.set_option(tcp::acceptor::reuse_address(false), ec);

        const asio::ip::address address = asio::ip::make_address(endpoint.host, ec);
        if (ec) {
            _reason = "listen address '" + endpoint.host + "' is not an address: " + ec.message();
            close();
            return false;
        }

        const tcp::endpoint bindTo(address, endpoint.port);
        _acceptor.bind(bindTo, ec);
        if (ec) {
            _reason = "could not bind " + endpoint.toString() + ": " + ec.message();
            close();
            return false;
        }

        _acceptor.listen(asio::socket_base::max_listen_connections, ec);
        if (ec) {
            _reason = "could not listen on " + endpoint.toString() + ": " + ec.message();
            close();
            return false;
        }
        return true;
    }

    [[nodiscard]] std::unique_ptr<IConnection> accept() override
    {
        if (!_acceptor.is_open()) return nullptr;

        tcp::socket      peer(_context);
        asio::error_code ec;
        _acceptor.accept(peer, ec);
        if (ec) {
            // A closed listener is the normal end of an accept loop, not a failure: the caller asked for it.
            if (ec != asio::error::operation_aborted && ec != asio::error::bad_descriptor) {
                _reason = "accept failed: " + ec.message();
            }
            return nullptr;
        }
        return std::make_unique<TcpAsioConnection>(std::move(peer));
    }

    bool send(std::span<const std::byte> data) override
    {
        if (!_socket.is_open()) {
            _reason = "send on a closed connection";
            return false;
        }
        asio::error_code ec;
        asio::write(_socket, asio::buffer(data.data(), data.size()), ec);
        if (ec) {
            _reason = "send failed: " + ec.message();
            return false;
        }
        return true;
    }

    bool recv(std::span<std::byte> buffer, size_t& received) override
    {
        received = 0;
        if (!_socket.is_open()) return false;

        asio::error_code ec;
        const size_t     bytes = _socket.read_some(asio::buffer(buffer.data(), buffer.size()), ec);
        if (ec) {
            if (ec == asio::error::eof || ec == asio::error::connection_reset) {
                // The peer closing is an end of stream, not a defect: received == 0 says exactly that.
                _socket.close();
                return true;
            }
            _reason = "receive failed: " + ec.message();
            return false;
        }
        received = bytes;
        return true;
    }

    void close() override
    {
        asio::error_code ec;
        if (_socket.is_open()) _socket.close(ec);
        ec.clear();
        if (_acceptor.is_open()) _acceptor.close(ec);
    }

    [[nodiscard]] bool isOpen() const override { return _socket.is_open() || _acceptor.is_open(); }

    [[nodiscard]] std::string_view reason() const override { return _reason; }

  private:
    asio::io_context _context;
    tcp::socket      _socket{_context};
    tcp::acceptor    _acceptor{_context};
    std::string      _reason;
};

} // namespace

std::unique_ptr<IConnection> createConnection(EConnectionKind kind)
{
    if (kind == EConnectionKind::Tcp) return std::make_unique<TcpAsioConnection>();

    // Udp and WebSocket have no backend in this build yet. Saying so here is what keeps the seam honest:
    // createConnection() never hands back something that cannot connect.
    return nullptr;
}

} // namespace ya
