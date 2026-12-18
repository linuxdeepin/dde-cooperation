// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "sessionworker.h"
#include "sessionproto.h"
#include "tunnelproto.h"

#include <QByteArray>
#include <QSignalSpy>

#include <string>

namespace {
proto::OriginMessage makeMsg(int mask, const std::string &json,
                             const std::string &id = "00000000-0000-0000-0000-000000000000")
{
    proto::OriginMessage msg;
    msg.id = FBE::uuid_t(id);
    msg.mask = mask;
    msg.json_msg = json;
    return msg;
}

std::string loginJson(const QString &pin)
{
    LoginMessage lm;
    lm.name = "peer-test";
    lm.auth = QByteArray(pin.toUtf8()).toBase64().toStdString();
    return lm.as_json().serialize();
}

std::string responseAuth(const proto::OriginMessage &resp)
{
    picojson::value v;
    const std::string err = picojson::parse(v, resp.json_msg);
    if (!err.empty())
        return "";
    LoginMessage msg;
    msg.from_json(v);
    return msg.auth;
}
}   // namespace

class SessionAuthSecurityTest : public ::testing::Test {
protected:
    std::shared_ptr<SessionWorker> worker;

    void SetUp() override
    {
        worker = std::make_shared<SessionWorker>();
    }
    void TearDown() override
    {
        if (worker) {
            worker->stop();
            worker.reset();
        }
    }

    proto::OriginMessage loginOn(const std::string &sid, const QString &pin = QStringLiteral("2468"))
    {
        worker->updatePincode(pin);
        proto::OriginMessage resp;
        auto req = makeMsg(REQ_LOGIN, loginJson(pin));
        worker->onReceivedMessage(sid, "127.0.0.1", req, &resp);
        return resp;
    }
};

TEST_F(SessionAuthSecurityTest, UnauthenticatedRpcRejected)
{
    worker->updatePincode("2468");
    const int masks[] = { REQ_FREE_SPACE, REQ_TRANS_DATAS, REQ_TRANS_CANCLE,
                          INFO_TRANS_COUNT, CAST_INFO, 99999 };
    QSignalSpy transSpy(worker.get(), &SessionWorker::onTransData);
    for (int mask : masks) {
        proto::OriginMessage resp;
        auto req = makeMsg(mask, R"({"id":"1","names":["a"],"token":"x","flag":true,"size":1})");
        worker->onReceivedMessage("unauth-session", "127.0.0.1", req, &resp);
        EXPECT_EQ(resp.mask, DO_FAILED) << "mask=" << mask;
        EXPECT_TRUE(resp.json_msg.empty()) << "mask=" << mask;
    }
    EXPECT_EQ(transSpy.count(), 0);
}

TEST_F(SessionAuthSecurityTest, EmptyPinAndEmptyAuthRejected)
{
    // Empty saved PIN must fail closed.
    proto::OriginMessage resp;
    auto emptyLogin = makeMsg(REQ_LOGIN, loginJson(""));
    worker->onReceivedMessage("s0", "127.0.0.1", emptyLogin, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    worker->updatePincode("2468");
    // Empty auth must be rejected even with a configured PIN.
    resp = proto::OriginMessage();
    auto req = makeMsg(REQ_LOGIN, loginJson(""));
    worker->onReceivedMessage("s1", "127.0.0.1", req, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    // Wrong PIN must be rejected.
    resp = proto::OriginMessage();
    auto bad = makeMsg(REQ_LOGIN, loginJson("0000"));
    worker->onReceivedMessage("s1", "127.0.0.1", bad, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());
}

TEST_F(SessionAuthSecurityTest, ValidLoginBindsOnlyToItsSession)
{
    auto loginResp = loginOn("s1");
    EXPECT_FALSE(responseAuth(loginResp).empty());

    proto::OriginMessage ok;
    auto freeReq = makeMsg(REQ_FREE_SPACE, R"({"total":1,"free":1})");
    worker->onReceivedMessage("s1", "127.0.0.1", freeReq, &ok);
    EXPECT_EQ(ok.mask, DO_SUCCESS);
    EXPECT_FALSE(ok.json_msg.empty());

    proto::OriginMessage other;
    worker->onReceivedMessage("s2", "127.0.0.1", freeReq, &other);
    EXPECT_EQ(other.mask, DO_FAILED);
    EXPECT_TRUE(other.json_msg.empty());

    worker->onSessionClosed("s1");
    proto::OriginMessage afterClose;
    worker->onReceivedMessage("s1", "127.0.0.1", freeReq, &afterClose);
    EXPECT_EQ(afterClose.mask, DO_FAILED);
    EXPECT_TRUE(afterClose.json_msg.empty());
}

TEST_F(SessionAuthSecurityTest, TunnelFrameRequiresAuthentication)
{
    auto msg = makeMsg(TUNNEL_DATA, std::string("\x00\x00\x00\x01payload", 11));
    QSignalSpy tunnelSpy(worker.get(), &SessionWorker::tunnelMessageReceived);
    EXPECT_FALSE(worker->onTunnelMessage("s1", "127.0.0.1", msg));
    EXPECT_EQ(tunnelSpy.count(), 0);

    loginOn("s1");
    EXPECT_TRUE(worker->onTunnelMessage("s1", "127.0.0.1", msg));
    EXPECT_EQ(tunnelSpy.count(), 1);

    EXPECT_FALSE(worker->onTunnelMessage("s2", "127.0.0.1", msg));
    EXPECT_EQ(tunnelSpy.count(), 1);
}

TEST_F(SessionAuthSecurityTest, ExternalHandlerNotCalledBeforeAuth)
{
    bool called = false;
    worker->setExtMessageHandler([&called](int32_t, const picojson::value &, std::string *) {
        called = true;
        return true;
    });
    worker->updatePincode("2468");
    proto::OriginMessage resp;
    auto req = makeMsg(REQ_FREE_SPACE, R"({"total":1,"free":1})");
    worker->onReceivedMessage("unauth", "127.0.0.1", req, &resp);
    EXPECT_FALSE(called);
    EXPECT_EQ(resp.mask, DO_FAILED);
}

TEST_F(SessionAuthSecurityTest, EmptyPinUpdateIgnored)
{
    loginOn("s1", "2468");
    worker->updatePincode("");
    // Existing non-empty pin remains usable on a fresh session.
    auto resp = proto::OriginMessage();
    auto req = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("s2", "127.0.0.1", req, &resp);
    EXPECT_FALSE(responseAuth(resp).empty());
}
