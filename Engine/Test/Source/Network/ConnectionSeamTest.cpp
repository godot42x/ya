// The connection seam: the endpoint value and the kind capability facts -- the parts that can be asserted
// without a socket or a device. The transport itself is covered end to end by AppAutomationControlJsTest, which
// drives the automation server over a real loopback port.

#include "Network/IConnection.h"
#include "Network/NetBackends.h"
#include "Network/NetEndpoint.h"

#include <gtest/gtest.h>

namespace
{

using namespace ya;

TEST(NetworkConnection, EndpointTextRoundTripsThroughParse)
{
    for (const EConnectionKind kind : {EConnectionKind::Tcp, EConnectionKind::Udp, EConnectionKind::WebSocket}) {
        const FNetEndpoint endpoint(kind, "127.0.0.1", 47321);
        const auto         parsed = FNetEndpoint::parse(endpoint.toString());
        ASSERT_TRUE(parsed.has_value()) << endpoint.toString();
        EXPECT_EQ(parsed->kind, kind);
        EXPECT_EQ(parsed->host, endpoint.host);
        EXPECT_EQ(parsed->port, endpoint.port);
        EXPECT_EQ(parsed->toString(), endpoint.toString());
    }
}

TEST(NetworkConnection, BareHostPortTakesTheDefaultKind)
{
    const auto parsed = FNetEndpoint::parse("localhost:8123");
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->kind, EConnectionKind::Tcp);
    EXPECT_EQ(parsed->host, "localhost");
    EXPECT_EQ(parsed->port, 8123);

    const auto asWs = FNetEndpoint::parse("example.com:9000", EConnectionKind::WebSocket);
    ASSERT_TRUE(asWs.has_value());
    EXPECT_EQ(asWs->kind, EConnectionKind::WebSocket);
}

TEST(NetworkConnection, MalformedEndpointTextIsRefused)
{
    for (const char* text : {"", "no-port", "tcp://", "tcp://:80", "tcp://host:", "tcp://host:0", "tcp://host:65536", "tcp://host:abc", "http://host:80", "tcp://ho st:80", "tcp://host:80/extra"}) {
        EXPECT_FALSE(FNetEndpoint::parse(text).has_value()) << text;
    }
}

TEST(NetworkConnection, LoopbackIsTheControlChannelAddress)
{
    const FNetEndpoint endpoint = FNetEndpoint::loopback(EConnectionKind::Tcp, 47321);
    EXPECT_TRUE(endpoint.valid());
    EXPECT_EQ(endpoint.host, "127.0.0.1");
    EXPECT_EQ(endpoint.port, 47321);
    EXPECT_EQ(endpoint.toString(), "tcp://127.0.0.1:47321");
}

TEST(NetworkConnection, BuildCarriesTcpAndNamesWhatItDoesNotCarry)
{
    static_assert(hasConnection(EConnectionKind::Tcp), "the automation channel needs a Tcp backend");
    static_assert(!hasConnection(EConnectionKind::Udp) && !hasConnection(EConnectionKind::WebSocket),
                  "no Udp or WebSocket backend exists yet");

    EXPECT_EQ(connectionKindName(EConnectionKind::Tcp), "Tcp");
    EXPECT_EQ(connectionKindName(EConnectionKind::Udp), "Udp");
    EXPECT_EQ(connectionKindName(EConnectionKind::WebSocket), "WebSocket");
    EXPECT_TRUE(missingConnectionReason(EConnectionKind::Tcp).empty());

    const auto tcp = createConnection(EConnectionKind::Tcp);
    ASSERT_NE(tcp, nullptr);
    EXPECT_EQ(tcp->kind(), EConnectionKind::Tcp);
    EXPECT_FALSE(tcp->isOpen()); // created, neither connected nor listening yet
    tcp->close();                // close on a fresh handle is a no-op, not a failure

    for (const EConnectionKind kind : {EConnectionKind::Udp, EConnectionKind::WebSocket}) {
        EXPECT_EQ(createConnection(kind), nullptr);
        EXPECT_FALSE(missingConnectionReason(kind).empty()) << connectionKindName(kind);
    }
}

} // namespace
