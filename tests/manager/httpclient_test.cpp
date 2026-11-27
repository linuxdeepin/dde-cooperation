// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "asioservice.h"
#include "http/http_client.h"
#include "http/https_client.h"
#include "manager/secureconfig.h"

#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

#include <chrono>

// A connection dropped before the response arrives must complete the pending
// request future. Otherwise FileClient::downloadFile() stays blocked in
// future::get() and FileClient::~FileClient(), which joins the download
// thread on the GUI thread, freezes the application on cancel.
TEST(HTTPClientExTest, DisconnectResolvesPendingRequest)
{
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
        // Accept the TCP connection but never complete the TLS handshake.
        while (QTcpSocket *socket = server.nextPendingConnection())
            socket->abort();
    });

    auto service = std::make_shared<AsioService>();
    service->Start();

    auto client = std::make_shared<NetUtil::HTTP::HTTPSClientEx>(
            service, SecureConfig::clientContext(),
            "127.0.0.1", server.serverPort());
    auto future = client->SendGetRequest("download/payload.txt&token=test",
                                         BaseKit::Timespan::seconds(30));

    // Keep the event loop alive so QTcpServer accepts and drops the socket;
    // the request timeout is 30 seconds, so a ready future here can only come
    // from the disconnect handler.
    for (int i = 0; i < 50
         && future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready;
         ++i) {
        QTest::qWait(100);
    }

    ASSERT_EQ(future.wait_for(std::chrono::milliseconds(0)), std::future_status::ready);
    EXPECT_THROW(future.get(), std::runtime_error);

    client->DisconnectAsync();
    client.reset();
    service->Stop();
}

namespace {

class DisconnectProbe : public NetUtil::HTTP::HTTPClient
{
public:
    using NetUtil::HTTP::HTTPClient::HTTPClient;

    bool completed {false};
    bool failed {false};
    std::string failure;

    void onReceivedResponse(const NetUtil::HTTP::HTTPResponse &) override { completed = true; }
    void onReceivedResponseError(const NetUtil::HTTP::HTTPResponse &,
                                 const std::string &error) override
    {
        failed = true;
        failure = error;
    }
};

}   // namespace

// A connection closed before all announced body bytes arrived is a truncated
// response, not a successful completion. Treating it as success made the
// receiver report a fully successful file transfer while the file on disk was
// only a few tens of KB.
TEST(HTTPClientTest, TruncatedContentLengthReportsError)
{
    auto service = std::make_shared<AsioService>();
    service->Start();

    DisconnectProbe client(service, "127.0.0.1", 1);

    const std::string partial =
            "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n0123456789";
    ASSERT_TRUE(client._response.ReceiveHeader(partial.data(), partial.size()));
    ASSERT_TRUE(client._response.body_length_provided());
    ASSERT_TRUE(client._response.IsPendingBody());

    client.onDisconnected();

    EXPECT_TRUE(client.failed);
    EXPECT_FALSE(client.completed);
    EXPECT_EQ(client.failure, "Response body truncated!");

    service->Stop();
}

// Without Content-Length the body is delimited by the connection itself, so a
// disconnect after some body bytes is still a valid end of the response.
TEST(HTTPClientTest, CloseDelimitedBodyCompletesOnDisconnect)
{
    auto service = std::make_shared<AsioService>();
    service->Start();

    DisconnectProbe client(service, "127.0.0.1", 1);

    const std::string partial =
            "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\n0123456789";
    ASSERT_TRUE(client._response.ReceiveHeader(partial.data(), partial.size()));
    ASSERT_FALSE(client._response.body_length_provided());

    client.onDisconnected();

    EXPECT_FALSE(client.failed);
    EXPECT_TRUE(client.completed);

    service->Stop();
}

namespace {

// FileClient downloads files through HTTPS (HTTPFileClient derives from
// HTTPSClientEx), so the truncation rule must exist on the TLS client too.
// It streams the body and calls ClearCache() per chunk, which invalidates
// body(); the check therefore relies on the accumulated body_size().
class HttpsDisconnectProbe : public NetUtil::HTTP::HTTPSClient
{
public:
    using NetUtil::HTTP::HTTPSClient::HTTPSClient;

    bool completed {false};
    bool failed {false};
    std::string failure;

    void onReceivedResponse(const NetUtil::HTTP::HTTPResponse &) override { completed = true; }
    void onReceivedResponseError(const NetUtil::HTTP::HTTPResponse &,
                                 const std::string &error) override
    {
        failed = true;
        failure = error;
    }
};

}   // namespace

TEST(HTTPSClientTest, TruncatedContentLengthReportsError)
{
    auto service = std::make_shared<AsioService>();
    service->Start();

    HttpsDisconnectProbe client(service, SecureConfig::clientContext(), "127.0.0.1", 1);

    const std::string partial =
            "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n0123456789";
    ASSERT_TRUE(client._response.ReceiveHeader(partial.data(), partial.size()));
    ASSERT_TRUE(client._response.body_length_provided());
    ASSERT_TRUE(client._response.IsPendingBody());
    ASSERT_EQ(client._response.body_size(), 10u);

    client.onDisconnected();

    EXPECT_TRUE(client.failed);
    EXPECT_FALSE(client.completed);
    EXPECT_EQ(client.failure, "Response body truncated!");

    service->Stop();
}

TEST(HTTPSClientTest, CloseDelimitedBodyCompletesOnDisconnect)
{
    auto service = std::make_shared<AsioService>();
    service->Start();

    HttpsDisconnectProbe client(service, SecureConfig::clientContext(), "127.0.0.1", 1);

    const std::string partial =
            "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\n0123456789";
    ASSERT_TRUE(client._response.ReceiveHeader(partial.data(), partial.size()));
    ASSERT_FALSE(client._response.body_length_provided());

    client.onDisconnected();

    EXPECT_FALSE(client.failed);
    EXPECT_TRUE(client.completed);

    service->Stop();
}
