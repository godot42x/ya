#include "App/Control/AutomationControlServer.h"

#include "Core/Log.h"
#include "Network/IConnection.h"

#include <array>
#include <string>

namespace ya
{

// The control channel is a TCP listener an external driver connects to. That transport is the Network seam now:
// this file names IConnection, and the socket library lives in Network/TcpAsioConnection.cpp. The request queue,
// the JSON-RPC line framing and the per-request completion handoff stay here -- they are the control plane's
// model of "who answers a request", not the transport's.
struct AppAutomationControlServer::ServerState
{
    std::unique_ptr<IConnection> listener;
};

AppAutomationControlServer::AppAutomationControlServer() = default;

AppAutomationControlServer::~AppAutomationControlServer()
{
    shutdown();
}

bool AppAutomationControlServer::init(uint16_t port)
{
    shutdown();
    if (port == 0) {
        return true;
    }

    // Reserve the port here, synchronously. The listener thread cannot report a bind failure back to the
    // caller, and a server that silently ends up disabled is worse than no server: the process stays up
    // looking healthy while every automation call fails to connect, so a caller that launched it waiting for
    // a port has no way to tell "still starting" from "never listening". Bind failure is the caller's to
    // handle, which is why the seam reports it from listen().
    const FNetEndpoint endpoint = FNetEndpoint::loopback(EConnectionKind::Tcp, port);

    std::unique_ptr<IConnection> listener = createConnection(EConnectionKind::Tcp);
    if (!listener || !listener->listen(endpoint)) {
        const std::string_view reason =
            listener ? listener->reason() : missingConnectionReason(EConnectionKind::Tcp);
        YA_CORE_ERROR("Automation control server failed to listen on {}:{}: {}",
                      endpoint.host,
                      endpoint.port,
                      reason);
        return false;
    }

    _serverState           = std::make_unique<ServerState>();
    _serverState->listener = std::move(listener);
    _port                  = port;
    _bStopRequested        = false;
    _bEnabled              = true;
    _listenerThread        = std::thread([this]()
                                         { listenerMain(); });
    YA_CORE_INFO("Automation control server listening on {}:{}", endpoint.host, endpoint.port);
    return true;
}

void AppAutomationControlServer::shutdown()
{
    _bStopRequested = true;
    _bEnabled       = false;

    // Closing the listener is what ends the accept loop: it returns nullptr instead of a peer.
    if (_serverState && _serverState->listener) {
        _serverState->listener->close();
    }

    if (_listenerThread.joinable()) {
        _listenerThread.join();
    }

    std::deque<RequestPtr> pending;
    {
        std::scoped_lock lock(_incomingMutex);
        pending.swap(_incomingRequests);
    }

    for (auto& request : pending) {
        completeRequest(request,
                        {
                            {"id", request->id},
                            {"ok", false},
                            {"error", "automation control server shutting down"},
                        });
    }

    _port = 0;
    _serverState.reset();
}

std::deque<AppAutomationControlServer::RequestPtr> AppAutomationControlServer::consumePendingRequests()
{
    std::deque<RequestPtr> incoming;
    {
        std::scoped_lock lock(_incomingMutex);
        incoming.swap(_incomingRequests);
    }
    return incoming;
}

void AppAutomationControlServer::completeRequest(const RequestPtr& request, nlohmann::json response)
{
    {
        std::scoped_lock lock(request->mutex);
        request->response   = std::move(response);
        request->bCompleted = true;
    }
    request->cv.notify_one();
}

bool AppAutomationControlServer::enqueueRequest(RequestPtr request)
{
    if (!_bEnabled || _bStopRequested) {
        return false;
    }

    std::scoped_lock lock(_incomingMutex);
    _incomingRequests.push_back(std::move(request));
    return true;
}

void AppAutomationControlServer::listenerMain()
{
    if (!_serverState || !_serverState->listener) {
        YA_CORE_ERROR("Automation control server missing runtime state");
        _bEnabled = false;
        return;
    }

    while (!_bStopRequested) {
        std::unique_ptr<IConnection> peer = _serverState->listener->accept();
        if (!peer) {
            // A closed listener is the normal end of this loop, not a failure: shutdown() asked for it.
            // A transient accept failure (a connection reset before it was accepted) leaves the listener
            // bound and open; that is not the end of the server.
            if (_bStopRequested || !_serverState->listener->isOpen()) {
                break;
            }
            continue;
        }

        servePeer(*peer);
    }
}

void AppAutomationControlServer::servePeer(IConnection& peer)
{
    std::array<std::byte, 4096> buffer{};
    std::string                 pending;

    while (!_bStopRequested) {
        size_t received = 0;
        if (!peer.recv(buffer, received) || received == 0) {
            // 0 bytes is the peer closing its side cleanly; false is a broken connection. Either way this
            // connection is finished, and the next one starts clean.
            return;
        }

        pending.append(reinterpret_cast<const char*>(buffer.data()), received);

        size_t newline = 0;
        while ((newline = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty()) {
                continue;
            }

            const nlohmann::json response = processRpcLine(line);
            if (!sendText(peer, response.dump() + "\n")) {
                // The peer went away mid-answer. Nothing to report: the next connection starts clean, exactly
                // as it did when the transport was a raw socket in this file.
                return;
            }
        }
    }
}

nlohmann::json AppAutomationControlServer::processRpcLine(const std::string& line)
{
    nlohmann::json request;
    try {
        request = nlohmann::json::parse(line);
    }
    catch (const std::exception& e) {
        return {
            {"id", nullptr},
            {"ok", false},
            {"error", std::string("invalid json: ") + e.what()},
        };
    }

    if (!request.is_object() || !request.contains("method") || !request["method"].is_string()) {
        return {
            {"id", request.value("id", nlohmann::json(nullptr))},
            {"ok", false},
            {"error", "request must be an object with string field 'method'"},
        };
    }

    auto pending    = std::make_shared<Request>();
    pending->id     = request.value("id", nlohmann::json(nullptr));
    pending->method = request["method"].get<std::string>();
    if (request.contains("params")) {
        pending->params = request["params"];
    }

    if (!enqueueRequest(pending)) {
        return {
            {"id", pending->id},
            {"ok", false},
            {"error", "automation control server is not accepting requests"},
        };
    }

    std::unique_lock lock(pending->mutex);
    pending->cv.wait(lock, [&]()
                     { return pending->bCompleted || _bStopRequested.load(); });
    if (!pending->bCompleted) {
        return {
            {"id", pending->id},
            {"ok", false},
            {"error", "automation control request interrupted"},
        };
    }
    return pending->response;
}

} // namespace ya
