// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "service/rpc/handlerpcservice.h"
#include "service/discoveryjob.h"
#include "service/comshare.h"
#include "common/commonstruct.h"
#include "common/constant.h"
#include "ipc/proto/comstruct.h"
#include "ipc/proto/backend.h"
#include "ipc/proto/chan.h"
#include "utils/config.h"
#include "utils/utils.h"
#include "protocol/version.h"
#include "co/json.h"
#include "stub.h"
#include "service/rpc/remoteservice.h"
#include "sslcertconf.h"
#include <QSharedPointer>
#include <thread>
#include <chrono>

// Stubs for DiscoveryJob methods that deref null _announcer_p / _discoverer_p.
static fastring fakeBaseInfo() { return fastring(); }
static fastring fakeUdpSendPackage() { return fastring(); }
static fastring fakeNodeInfoStr() { return fastring(); }
static void fakeHandleUpdPackage(const QString &, const QString &) {}
static void fakeUpdateAnnouncShare(const bool, const fastring) {}
static void fakeUpdateAnnouncApp(bool, const fastring) {}

// Stubs for startRemoteServer dependencies (SSL cert + RPC listen).
static bool fakeGenerateCertificate(const std::string &) { return true; }
static std::string fakeGetCertificatePath() { return "/tmp/fake_cert.pem"; }
static void fakeStartRpcListen(const char *, const char *, const quint16,
                               const std::function<void(int, const fastring &, const uint16)> &) {}

static void installDiscoveryStubs(Stub &stub)
{
    stub.set(ADDR(DiscoveryJob, baseInfo), fakeBaseInfo);
    stub.set(ADDR(DiscoveryJob, udpSendPackage), fakeUdpSendPackage);
    stub.set(ADDR(DiscoveryJob, nodeInfoStr), fakeNodeInfoStr);
    stub.set(ADDR(DiscoveryJob, handleUpdPackage), fakeHandleUpdPackage);
    stub.set(ADDR(DiscoveryJob, updateAnnouncShare), fakeUpdateAnnouncShare);
    stub.set(ADDR(DiscoveryJob, updateAnnouncApp), fakeUpdateAnnouncApp);
}

TEST(HandleRpcServiceTest, ConstructorNoCrash)
{
    HandleRpcService svc;
    SUCCEED();
}

TEST(HandleRpcServiceTest, CheckConnectedFalse)
{
    HandleRpcService svc;
    EXPECT_FALSE(svc.checkConnected());
}

TEST(HandleRpcServiceTest, HandleRpcLoginTrue)
{
    HandleRpcService svc;
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
    svc.handleRpcLogin(true, "target", "app", "1.2.3.4");
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRpcLoginFalse)
{
    HandleRpcService svc;
    svc.handleRpcLogin(false, "target", "app", "1.2.3.4");
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteApplyTransFileApply)
{
    HandleRpcService svc;
    ApplyTransFiles info;
    info.appname = "app";
    info.tarAppname = "target";
    info.type = APPLY_TRANS_APPLY;
    co::Json json = info.as_json();
    EXPECT_TRUE(svc.handleRemoteApplyTransFile(json));
}

TEST(HandleRpcServiceTest, HandleRemoteApplyTransFileConfirm)
{
    HandleRpcService svc;
    ApplyTransFiles info;
    info.appname = "app";
    info.tarAppname = "target";
    info.type = APPLY_TRANS_CONFIRM;
    co::Json json = info.as_json();
    EXPECT_TRUE(svc.handleRemoteApplyTransFile(json));
}

TEST(HandleRpcServiceTest, HandleRemoteLoginWrongVersion)
{
    HandleRpcService svc;
    UserLoginInfo lo;
    lo.version = "9.9.9";
    lo.appName = "app";
    lo.selfappName = "self";
    lo.auth = "";
    co::Json json = lo.as_json();
    EXPECT_TRUE(svc.handleRemoteLogin(json));
}

TEST(HandleRpcServiceTest, HandleRemoteLoginValidAuth)
{
    HandleRpcService svc;
    DaemonConfig::instance()->setPin("123456");
    UserLoginInfo lo;
    lo.version = UNIAPI_VERSION;
    lo.appName = "app";
    lo.selfappName = "self";
    lo.my_name = "myhost";
    lo.my_uid = "uid";
    lo.session_id = "sess";
    lo.ip = "1.2.3.4";
    lo.auth = Util::encodeBase64("123456").c_str();
    co::Json json = lo.as_json();
    EXPECT_TRUE(svc.handleRemoteLogin(json));
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
}

TEST(HandleRpcServiceTest, HandleRemoteLoginBadAuth)
{
    HandleRpcService svc;
    DaemonConfig::instance()->setPin("123456");
    UserLoginInfo lo;
    lo.version = UNIAPI_VERSION;
    lo.appName = "app";
    lo.selfappName = "self";
    lo.auth = Util::encodeBase64("wrong").c_str();
    co::Json json = lo.as_json();
    EXPECT_TRUE(svc.handleRemoteLogin(json));
}

TEST(HandleRpcServiceTest, HandleRemoteLoginNoAuthNoConfirm)
{
    HandleRpcService svc;
    UserLoginInfo lo;
    lo.version = UNIAPI_VERSION;
    lo.appName = "app";
    lo.selfappName = "self";
    lo.auth = "";
    co::Json json = lo.as_json();
    EXPECT_TRUE(svc.handleRemoteLogin(json));
}

TEST(HandleRpcServiceTest, HandleRemoteDisc)
{
    HandleRpcService svc;
    MiscJsonCall mis;
    mis.app = "app";
    mis.json = "{}";
    co::Json json = mis.as_json();
    svc.handleRemoteDisc(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteFileBlock)
{
    HandleRpcService svc;
    FSDataBlock db;
    db.job_id = 1;
    co::Json json = db.as_json();
    svc.handleRemoteFileBlock(json, fastring(""));
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteReport)
{
    HandleRpcService svc;
    FSReport rep;
    rep.job_id = 1;
    rep.result = OK;
    co::Json json = rep.as_json();
    svc.handleRemoteReport(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteReportIOError)
{
    HandleRpcService svc;
    FSReport rep;
    rep.job_id = 1;
    rep.result = IO_ERROR;
    co::Json json = rep.as_json();
    svc.handleRemoteReport(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteJobCancel)
{
    HandleRpcService svc;
    FileTransJobAction act;
    act.job_id = 1;
    act.appname = "app";
    act.type = TRANS_CANCEL;
    co::Json json = act.as_json();
    svc.handleRemoteJobCancel(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleTransJobWriteNotConfirmed)
{
    HandleRpcService svc;
    FileTransJob job;
    job.job_id = 1;
    job.write = true;
    job.app_who = "app";
    co::Json json = job.as_json();
    svc.handleTransJob(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareConnectNotCooperating)
{
    Stub stub;
    installDiscoveryStubs(stub);
    HandleRpcService svc;
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
    ShareConnectApply lo;
    lo.appName = "app";
    lo.tarAppname = "target";
    lo.tarIp = "1.2.3.4";
    lo.ip = "1.2.3.4";
    lo.data = "data";
    co::Json json = lo.as_json();
    svc.handleRemoteShareConnect(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareConnectWhileCooperating)
{
    Stub stub;
    installDiscoveryStubs(stub);
    HandleRpcService svc;
    Comshare::instance()->updateStatus(CURRENT_STATUS_SHARE_START);
    ShareConnectApply lo;
    lo.appName = "app";
    lo.tarAppname = "target";
    lo.tarIp = "1.2.3.4";
    co::Json json = lo.as_json();
    svc.handleRemoteShareConnect(json);
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
}

TEST(HandleRpcServiceTest, HandleRemoteShareDisConnect)
{
    Stub stub;
    installDiscoveryStubs(stub);
    HandleRpcService svc;
    ShareDisConnect sd;
    sd.appName = "app";
    sd.tarAppname = "target";
    sd.msg = "bye";
    co::Json json = sd.as_json();
    svc.handleRemoteShareDisConnect(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareConnectReplyConfirm)
{
    Stub stub;
    installDiscoveryStubs(stub);
    HandleRpcService svc;
    ShareConnectReply rep;
    rep.appName = "app";
    rep.tarAppname = "target";
    rep.reply = SHARE_CONNECT_COMFIRM;
    rep.ip = "1.2.3.4";
    co::Json json = rep.as_json();
    svc.handleRemoteShareConnectReply(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareConnectReplyRefuse)
{
    HandleRpcService svc;
    ShareConnectReply rep;
    rep.appName = "app";
    rep.tarAppname = "target";
    rep.reply = SHARE_CONNECT_REFUSE;
    co::Json json = rep.as_json();
    svc.handleRemoteShareConnectReply(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareStart)
{
    HandleRpcService svc;
    ShareStart st;
    st.appName = "app";
    st.tarAppname = "target";
    st.ip = "1.2.3.4";
    st.port = 24802;
    co::Json json = st.as_json();
    svc.handleRemoteShareStart(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareStartRes)
{
    HandleRpcService svc;
    ShareStartRmoteReply r;
    r.result = true;
    r.tarAppname = "target";
    co::Json json = r.as_json();
    svc.handleRemoteShareStartRes(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareStartResFail)
{
    HandleRpcService svc;
    ShareStartRmoteReply r;
    r.result = false;
    r.tarAppname = "target";
    r.errorMsg = "err";
    co::Json json = r.as_json();
    svc.handleRemoteShareStartRes(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteShareStop)
{
    HandleRpcService svc;
    ShareStop st;
    st.appName = "app";
    st.tarAppname = "target";
    st.flags = SHARE_STOP_ALL;
    co::Json json = st.as_json();
    svc.handleRemoteShareStop(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteDisConnectCb)
{
    HandleRpcService svc;
    ShareDisConnect sd;
    sd.appName = "app";
    sd.tarAppname = "target";
    co::Json json = sd.as_json();
    svc.handleRemoteDisConnectCb(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemotePingSearchPing)
{
    HandleRpcService svc;
    PingPong pp;
    pp.appName = "app";
    pp.ip = "search-ping";
    co::Json json = pp.as_json();
    svc.handleRemotePing(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemotePingNormal)
{
    HandleRpcService svc;
    PingPong pp;
    pp.appName = "app";
    pp.ip = "1.2.3.4";
    co::Json json = pp.as_json();
    svc.handleRemotePing(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteDisApplyShareConnect)
{
    HandleRpcService svc;
    ShareConnectDisApply sd;
    sd.appName = "app";
    sd.tarAppname = "target";
    co::Json json = sd.as_json();
    svc.handleRemoteDisApplyShareConnect(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleRemoteSearchIp)
{
    Stub stub;
    installDiscoveryStubs(stub);
    HandleRpcService svc;
    co::Json json;
    svc.handleRemoteSearchIp(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HanldeRemoteDiscover)
{
    Stub stub;
    installDiscoveryStubs(stub);
    HandleRpcService svc;
    DiscoverInfo dis;
    dis.ip = "1.2.3.4";
    dis.msg = "msg";
    co::Json json = dis.as_json();
    svc.hanldeRemoteDiscover(json);
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleTimeOutEmpty)
{
    HandleRpcService svc;
    svc.handleTimeOut();
    SUCCEED();
}

TEST(HandleRpcServiceTest, HandleStartTimer)
{
    HandleRpcService svc;
    svc.handleStartTimer();
    svc.handleStartTimer();
    SUCCEED();
}

// Regression: malformed JSON must produce an error response on _outgo_chan
// with the original message type, so callers don't mismatch answers.
TEST(HandleRpcServiceTest, MalformedJsonReturnsErrorResponse)
{
    Stub stub;
    stub.set(ADDR(SslCertConf, generateCertificate), fakeGenerateCertificate);
    stub.set(ADDR(SslCertConf, getCertificatePath), fakeGetCertificatePath);
    stub.set(ADDR(RemoteServiceBinder, startRpcListen), fakeStartRpcListen);

    // Drain stale responses left by prior test cases so this test only
    // observes its own TRANSJOB answer, not leftover LOGIN_INFO data.
    OutData drain;
    while (true) {
        _outgo_chan >> drain;
        if (!_outgo_chan.done())
            break;
    }

    HandleRpcService svc;
    // _rpc is private; -fno-access-control grants access.
    svc._rpc = QSharedPointer<RemoteServiceBinder>(new RemoteServiceBinder());

    // Start the channel-processing loop (runs in a detached std::thread).
    svc._remote_server_stop = false;
    svc.startRemoteServer(UNI_RPC_PORT_BASE);

    // Push malformed JSON into _income_chan.
    IncomeData indata;
    indata.type = TRANSJOB;
    indata.json = "{{invalid";
    indata.peer = "127.0.0.1";
    _income_chan << indata;

    // Read response from _outgo_chan, filtering by TRANSJOB type with a
    // deadline so stale messages of other types are skipped.
    OutData outdata;
    bool got = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        _outgo_chan >> outdata;
        if (!_outgo_chan.done())
            continue;
        if (outdata.type == TRANSJOB) {
            got = true;
            break;
        }
    }

    ASSERT_TRUE(got) << "No TRANSJOB response received from _outgo_chan";
    EXPECT_EQ(outdata.type, TRANSJOB);
    co::Json resp = json::parse(outdata.json);
    EXPECT_FALSE(resp.is_null());
    EXPECT_FALSE(resp.get("result").as_bool());

    // Stop the detached loop: set the stop flag and push a dummy message
    // to unblock the _income_chan read, then wait for the thread to exit.
    svc._remote_server_stop = true;
    IncomeData dummy;
    dummy.type = LOGIN_RESULT;
    dummy.json = "{}";
    dummy.peer = "127.0.0.1";
    _income_chan << dummy;
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
}
