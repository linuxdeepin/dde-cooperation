// SPDX-FileCopyrightText: 2023-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "handleipcservice.h"
#include "sendipcservice.h"
#include "service/rpc/sendrpcservice.h"
#include "service/share/sharecooperationservice.h"
#include "service/share/sharecooperationservicemanager.h"
#include "ipc/proto/chan.h"
#include "ipc/proto/comstruct.h"
#include "ipc/backendservice.h"
#include "common/constant.h"
#include "common/commonstruct.h"
#include "service/comshare.h"
#include "service/discoveryjob.h"
#include "utils/config.h"
#include "service/jobmanager.h"
#include "protocol/version.h"

#include <QPointer>

HandleIpcService::HandleIpcService(QObject *parent)
    : QObject(parent)
{
    // init and start backend IPC
    ipcServiceStart();
}

HandleIpcService::~HandleIpcService()
{
}

void HandleIpcService::ipcServiceStart()
{
    createIpcBackend(UNI_IPC_BACKEND_PORT);
    createIpcBackend(UNI_IPC_BACKEND_COOPER_TRAN_PORT);
    createIpcBackend(UNI_IPC_BACKEND_DATA_TRAN_PORT);
}

void HandleIpcService::createIpcBackend(const quint16 port)
{
    if (_backendIpcServices.contains(port)) {
        ELOG << "this port has backend!!!!!! port = " << port;
        return;
    }
    QSharedPointer<BackendService> _backendIpcService(new BackendService);
    _backendIpcServices.insert(port, _backendIpcService);

    QPointer<HandleIpcService> self = this;
    UNIGO([self, _backendIpcService]() {
        while(!self.isNull()) {
            BridgeJsonData bridge;
            _backendIpcService->bridgeChan()->operator>>(bridge); //300ms超时
            if (!_backendIpcService->bridgeChan()->done()) {
                // timeout, next read
                continue;
            }

            LOG_IF(FLG_log_detail) << "HandleIpcService get bridge json: " << bridge.type << " json:" << bridge.json;
            co::Json json_obj = json::parse(bridge.json);
            if (json_obj.is_null()) {
                ELOG << "parse error from: " << bridge.json;
                continue;
            }
            self->handleAllMsg(_backendIpcService, bridge.type, json_obj);
        }
    });

    connect(this, &HandleIpcService::connectClosed, this, &HandleIpcService::handleConnectClosed);
    // start ipc services
    ipc::BackendImpl *backendimp = new ipc::BackendImpl();
    backendimp->setInterface(_backendIpcService.data());
    rpc::Server().add_service(backendimp, [this](int type, const fastring &ip, const uint16 port){
        Q_UNUSED(ip);
        if (type == 0)
            emit this->connectClosed(port);
    }).start("127.0.0.1", port, "/backend",
             QString::number(quintptr(_backendIpcService.data())).toStdString().c_str(), "");
}

void HandleIpcService::handleAllMsg(const QSharedPointer<BackendService> backend, const uint type, co::Json &msg)
{
    switch (type) {
    case IPC_PING:
    {
        BridgeJsonData res;
        res.type = IPC_PING;
        res.json = handlePing(msg).toStdString();

        backend->bridgeResult()->operator<<(res);
        break;
    }
    case MISC_MSG:
    {
        MiscJsonCall call;
        call.from_json(msg);
        SendRpcService::instance()->doSendProtoMsg(MISC, call.app.c_str(), msg.str().c_str());
        break;
    }
    case BACK_TRY_CONNECT:
    {
        handleTryConnect(msg);
        break;
    }
    case BACK_TRY_TRANS_FILES:
    {
        ipc::TransFilesParam param;
        param.from_json(msg);
        QString session = QString(param.session.c_str());
        QString savedir = QString(param.savedir.c_str());
        QStringList paths;
        for (uint32 i = 0; i < param.paths.size(); i++) {
            paths << param.paths[i].c_str();
        }

        newTransSendJob(session, param.targetSession.c_str(), param.id, paths, param.sub, savedir);
        break;
    }
    case BACK_RESUME_JOB:
    case BACK_CANCEL_JOB:
    {
        bool ok = handleJobActions(type, msg);
        co::Json resjson = {
            { "result", ok },
            { "msg", msg.str() }
        };

        BridgeJsonData res;
        res.type = type;
        res.json = resjson.str();

        backend->bridgeResult()->operator<<(res);
        break;
    }
    case BACK_GET_DISCOVERY:
    {
        handleGetAllNodes(backend);
        break;
    }
    case BACK_GET_PEER:
    {
        break;
    }
    case BACK_FS_CREATE:
    {
        break;
    }
    case BACK_FS_DELETE:
    {
        break;
    }
    case BACK_FS_RENAME:
    {
        break;
    }
    case BACK_FS_PULL:
    {
        break;
    }
    case BACK_DISC_REGISTER:
    {
        handleNodeRegister(false, msg);
        break;
    }
    case BACK_DISC_UNREGISTER:
    {
        handleNodeRegister(true, msg);
        break;
    }
    case BACK_APPLY_TRANS_FILES:
    {
        handleBackApplyTransFiles(msg);
        break;
    }
    case BACK_SHARE_CONNECT:
    {
        // 发送连接请求到被控制端
        handleShareConnect(msg);
        break;
    }
    case BACK_SHARE_DISCONNECT: {
        handleShareDisConnect(msg);
        break;
    }
    case BACK_SHARE_CONNECT_REPLY:
    {
        // 回复控制端接受控制还是拒绝控制
        handleShareConnectReply(msg);
        break;
    }
    case BACK_SHARE_START:
    {
        // 客户端发送配置文件到后端
        // 后端启动键鼠共享
        // 发送ip信息到被控制端告诉被控制端启动连接
        handleShareStart(msg);
        break;
    }
    case BACK_SHARE_STOP: {
        // 两端都可以共享，通知远端，在停止自己
        handleShareStop(msg);
        break;
    }
    case BACK_DISCONNECT_CB: {
        handleDisConnectCb(msg);
        break;
    }
    case BACK_SHARE_DISAPPLY_CONNECT: {
        handleShareConnectDisApply(msg);
        break;
    }
    case BACK_SEARCH_IP_DEVICE: { // 搜索设备
        handleSearchDevice(msg);
        break;
    }
    case BACK_REPLY_PAIRING: {
        handleReplyPairing(msg);
        break;
    }
    default:
        break;
    }
}

QString HandleIpcService::handlePing(const co::Json &msg)
{
    //check session or gen new one
    ipc::PingBackParam param;
    param.from_json(msg);

    fastring my_ver(BACKEND_PROTO_VERSION);
    if (my_ver.compare(param.version) != 0) {
        DLOG << param.version << " =version not match= " << my_ver;
        return QString();
    }
    QString appName = param.who.c_str();
    // gen new one
    QString sesid = co::randstr(appName.toStdString().c_str(), 8).c_str(); // 长度为8的16进制字符串
    _sessionIDs.insert(appName, sesid);
    // 创建新的sessionid
    SendIpcService::instance()->handleSaveSession(appName, sesid, static_cast<uint16>(param.cb_port));
    return sesid;
}

void HandleIpcService::newTransSendJob(QString session, const QString targetSession, int32 jobId, QStringList paths, bool sub, QString savedir)
{
    auto s = _sessionIDs.key(session);
    if (s.isEmpty()) {
        DLOG << "this session is invalid." << session.toStdString();
        return;
    }

    int32 id = jobId;
    fastring who = s.toStdString();
    fastring savepath = savedir.toStdString();

    co::Json pathjson;
    for (QString path : paths) {
        fastring filepath = path.toStdString();
        pathjson.push_back(filepath);
    }
    FileTransJob job;
    job.app_who = who;
    job.targetAppname = targetSession.toStdString();
    job.job_id = id;
    job.save_path = savepath;
    job.include_hidden = false;
    job.sub = sub;
    job.write = false;
    job.path = pathjson.str();
    {
        QMutexLocker lk(&_ips_lock);
        job.ip = _ips.value(who.c_str()).toStdString();
    }
    if (job.ip.empty()) {
        ELOG << "create trans file job to remote ip is empty, appName = " << who;
    }

    SendIpcService::instance()->handleAddJob(s, jobId);
    JobManager::instance()->handleRemoteRequestJob(job.as_json().str().c_str(), nullptr);
}

void HandleIpcService::handleNodeRegister(bool unreg, const co::Json &info)
{
    AppPeerInfo appPeer;
    appPeer.from_json(info);
    if (unreg) {
        fastring appname = appPeer.appname;
        // 移除ping
        SendRpcService::instance()->removePing(appname.c_str());
        SendIpcService::instance()->removeSessionByAppName(appname.c_str());
    }
    DiscoveryJob::instance()->updateAnnouncApp(unreg, info.as_string());
}

void HandleIpcService::handleGetAllNodes(const QSharedPointer<BackendService> _backendIpcService)
{
    auto nodes = DiscoveryJob::instance()->getNodes();
    NodeList nodeInfos;
    for (const auto &node : nodes) {
        co::Json nodejs;
        nodejs.parse_from(node);
        NodeInfo info;
        info.from_json(nodejs);
        nodeInfos.peers.push_back(info);
    }
    auto _base = DiscoveryJob::instance()->baseInfo();
    co::Json _base_json;
    if (_base_json.parse_from(_base)) {
        NodePeerInfo _info;
        _info.from_json(_base_json);
        NodeInfo info;
        info.os = _info;
        nodeInfos.peers.push_back(info);
    }

    BridgeJsonData res;
    res.type = BACK_GET_DISCOVERY;
    res.json = nodeInfos.as_json().str();

    _backendIpcService->bridgeResult()->operator<<(res);
}

void HandleIpcService::handleBackApplyTransFiles(co::Json param)
{
     // 远程发送
    ApplyTransFiles info;
    info.from_json(param);
    info.selfIp = Util::getFirstIp();
    info.selfPort = UNI_RPC_PORT_BASE;
    SendRpcService::instance()->doSendProtoMsg(TRANS_APPLY,info.appname.c_str(), info.as_json().str().c_str());
}

void HandleIpcService::handleConnectClosed(const quint16 port)
{
    // 不延时，还是可以ping通，资源还没有回收
    QTimer::singleShot(1000, this, [port]{
        SendIpcService::instance()->handleConnectClosed(port);
    });
}

void HandleIpcService::handleTryConnect(co::Json json)
{
    ipc::ConnectParam param;
    param.from_json(json);
    QString appName(param.appName.c_str());
    QString ip(param.host.c_str());
    {
        QMutexLocker lk(&_ips_lock);
        _ips.remove(appName);
        _ips.insert(appName, ip);
    }

    QString pass(param.password.c_str());
    QString targetAppname = param.targetAppname.empty() ? appName : param.targetAppname.c_str();
    UserLoginInfo login;

    // UT-2026-0142 加固：协同连接不再以空密码登录。
    // 已配对：携带配对凭据；未配对：标记配对请求，等待对端用户确认后回传凭据；
    // 数据迁移：用户输入的 PIN 原样认证（沿用既有流程）。
    const QString pairCred = DaemonConfig::instance()->pairCred(ip);
    login.name = param.appName;
    login.pairing = pass.isEmpty() && pairCred.isEmpty();
    login.auth = Util::encodeBase64(login.pairing
                                            ? ""
                                            : (pass.isEmpty() ? pairCred : pass).toStdString().c_str());
    DaemonConfig::instance()->setLastPeer(appName, ip);
    if (login.pairing)
        DaemonConfig::instance()->pairingCredAwaitAdd(ip);

    std::string uuid = Util::genUUID();
    login.my_uid = uuid;
    login.my_name = Util::getHostname();
    login.selfappName = param.appName;
    login.appName = targetAppname.toStdString();

    login.session_id = uuid;
    login.version = UNIAPI_VERSION;
    login.ip = Util::getFirstIp();
    LOG << " rcv client connet to " << ip.toStdString() << appName.toStdString();
    // 创建远程发送的work
    SendRpcService::instance()->createRpcSender(param.appName.c_str(), ip, UNI_RPC_PORT_BASE);
    SendRpcService::instance()->setTargetAppName(appName, targetAppname);
    SendRpcService::instance()->doSendProtoMsg(LOGIN_INFO, appName, login.as_json().str().c_str());

}

bool HandleIpcService::handleJobActions(const uint type, co::Json &msg)
{
    ipc::TransJobParam param;
    param.from_json(msg);
    int jobid = param.job_id;
    uint action_type;
    QString appName(param.appname.c_str());
    if (BACK_RESUME_JOB == type) {
        action_type = TRANS_RESUME;
    } else if (BACK_CANCEL_JOB == type) {
        action_type = TRANS_CANCEL;
    } else {
        action_type = TRANS_PAUSE;
        DLOG << "unsupport job action: PAUSE.";
    }

    FileTransJobAction action;
    action.job_id = (jobid);
    action.appname = (param.appname);
    action.type = (type);

    //LOG << " send job action to " << appName.toStdString() <<  " type: " << action_type;
    SendRpcService::instance()->doSendProtoMsg(action_type, appName, action.as_json().str().c_str(), QByteArray());

    return JobManager::instance()->doJobAction(type, jobid);
}

void HandleIpcService::handleShareStart(co::Json json)
{
    ShareStart st;
    st.from_json(json);
    st.ip = st.ip.empty() ? Util::getFirstIp() : st.ip;
    st.port = st.port == 0 ? UNI_SHARE_SERVER_PORT : st.port;
    st.tarAppname = st.tarAppname.empty() ? st.appName : st.tarAppname;

    // 读取相应的配置配置Barrier
    if (!ShareCooperationServiceManager::instance()->server()->setServerConfig(st.config)) {
        ShareEvents ev;
        ev.eventType = FRONT_SHARE_START_REPLY;
        ShareStartReply reply;
        reply.result = false;
        reply.isRemote = false;
        reply.errorMsg = "init server error! param = " + json.str();
        ev.data = reply.as_json().str();
        auto req = ev.as_json();
        // 通知前端
        req.add_member("api", "Frontend.shareEvents");
        SendIpcService::instance()->handleSendToClient(st.tarAppname.c_str(), req.str().c_str());
        return;
    }

    // 启动服务器
    ShareCooperationServiceManager::instance()->startServer(st.as_json().str().c_str());
}

void HandleIpcService::handleShareConnect(co::Json json)
{
    ShareConnectApply param;
    param.from_json(json);
    QString appName(param.appName.c_str());
    QString targetIp(param.tarIp.c_str());
    {
        QMutexLocker lk(&_ips_lock);
        _ips.remove(appName);
        _ips.insert(appName, targetIp);
    }
    QString targetAppname = param.tarAppname.empty() ? appName : param.tarAppname.c_str();

    param.ip = Util::getFirstIp();
    LOG << " rcv share connet to " << targetIp.toStdString() << appName.toStdString();
    // 创建远程发送的work
    SendRpcService::instance()->createRpcSender(appName, targetIp, UNI_RPC_PORT_BASE);
    // UT-2026-0142：记录本机用户主动发起的连接，SHARE_START 门禁据此放行对端回包
    Comshare::instance()->addPendingShareConnect(targetIp);
    // 发送给被控制端请求共享连接
    SendRpcService::instance()->doSendProtoMsg(APPLY_SHARE_CONNECT, appName, param.as_json().str().c_str());
    Comshare::instance()->updateStatus(CURRENT_STATUS_SHARE_CONNECT);
}

void HandleIpcService::handleShareDisConnect(co::Json json)
{
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
    ShareDisConnect info;
    info.from_json(json);
    info.tarAppname = info.tarAppname.empty() ? info.appName : info.tarAppname;
    DiscoveryJob::instance()->updateAnnouncShare(true);
    SendRpcService::instance()->doSendProtoMsg(APPLY_SHARE_DISCONNECT, info.appName.c_str(),
                                               info.as_json().str().c_str());
}

void HandleIpcService::handleShareConnectReply(co::Json json)
{
    ShareConnectReply reply;
    reply.from_json(json);
    if (reply.reply == SHARE_CONNECT_REFUSE)
        Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
    // 回复控制端连接结果
    SendRpcService::instance()->doSendProtoMsg(APPLY_SHARE_CONNECT_RES,
                                               reply.appName.c_str(), json.str().c_str());
}
// 取消协同申请
void HandleIpcService::handleShareConnectDisApply(co::Json json)
{
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
    ShareConnectDisApply reply;
    reply.from_json(json);

    reply.ip = Util::getFirstIp();
    // UT-2026-0142：本机用户取消连接，作废待确认状态，避免陈旧放行
    QString peerIp;
    {
        QMutexLocker lk(&_ips_lock);
        peerIp = _ips.value(QString(reply.appName.c_str()));
    }
    Comshare::instance()->removePendingShareConnect(peerIp);
    // 回复控制端连接结果
    SendRpcService::instance()->doSendProtoMsg(DISAPPLY_SHARE_CONNECT,
                                               reply.appName.c_str(), json.str().c_str());

}

void HandleIpcService::handleShareStop(co::Json json)
{
    ShareStop st;
    st.from_json(json);
    // 停止自己的共享
    if (st.flags == ShareStopFlag::SHARE_STOP_ALL) {
        ShareCooperationServiceManager::instance()->stop();
        DiscoveryJob::instance()->updateAnnouncShare(true);
    } else if (st.flags == ShareStopFlag::SHARE_STOP_CLIENT) {
        st.flags = ShareStopFlag::SHARE_STOP_SERVER;
        ShareCooperationServiceManager::instance()->client()->stopBarrier();
    } else {
        st.flags = ShareStopFlag::SHARE_STOP_CLIENT;
        ShareCooperationServiceManager::instance()->stopServer();
    }
    // 通知远端
    SendRpcService::instance()->doSendProtoMsg(SHARE_STOP, st.appName.c_str(),
                                               st.as_json().str().c_str());
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
}

void HandleIpcService::handleDisConnectCb(co::Json json)
{
    ShareDisConnect info;
    info.from_json(json);
    info.tarAppname = info.tarAppname.empty() ? info.appName : info.tarAppname;
    SendRpcService::instance()->doSendProtoMsg(DISCONNECT_CB, info.tarAppname.c_str(),
                                               info.as_json().str().c_str());

    SendRpcService::instance()->removePing(info.tarAppname.c_str());
    Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
}

void HandleIpcService::handleShareServerStart(const bool ok, const QString msg)
{
    co::Json json;
    if (!json.parse_from(msg.toStdString())) {
        ELOG << "handleShareServerStart parse json error!!!!";
        Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
        return;
    }
    ShareStart st;
    st.from_json(json);
    if (!ok) {
        ShareEvents ev;
        ev.eventType = FRONT_SHARE_START_REPLY;
        ShareStartReply reply;
        reply.result = false;
        reply.isRemote = false;
        reply.errorMsg = "init server error! param = " + json.str();
        ev.data = reply.as_json().str();
        auto req = ev.as_json();
        // 通知前端
        req.add_member("api", "Frontend.shareEvents");
        SendIpcService::instance()->handleSendToClient(st.tarAppname.c_str(), req.str().c_str());
        Comshare::instance()->updateStatus(CURRENT_STATUS_DISCONNECT);
        return;
    }
    Comshare::instance()->updateStatus(CURRENT_STATUS_SHARE_START);
    // 通知远端启动客户端连接到这里的batter服务器
    SendRpcService::instance()->doSendProtoMsg(SHARE_START, st.appName.c_str(),
                                               st.as_json().str().c_str());
}

void HandleIpcService::handleSearchDevice(co::Json json)
{
    SearchDevice de;
    de.from_json(json);
    QUNIGO([de](){
        DiscoveryJob::instance()->searchDeviceByIp(de.ip.c_str(), de.remove);
    });
}

// 本机用户对首连配对请求的确认结果
void HandleIpcService::handleReplyPairing(co::Json json)
{
    const bool agree = json.get("agree").as_bool();
    const QString ip(json.get("ip").as_c_str());
    const QString peerName = DaemonConfig::instance()->pairingConfirmTake(ip);
    if (peerName.isEmpty()) {
        WLOG << "replyPairing without pending request, ip = " << ip.toStdString();
        return;
    }
    if (!agree) {
        WLOG << "pairing with " << ip.toStdString() << " rejected by user";
        // 评审 M02：向发起方回执拒绝（空凭据），其收到后清理在途状态、终止等待
        co::Json msg;
        msg = {
            { "cred", "" },
            { "name", Util::getHostname() },
            { "ip", Util::getFirstIp() },
        };
        SendRpcService::instance()->createRpcSender("dde-cooperation", ip, UNI_RPC_PORT_BASE);
        SendRpcService::instance()->doSendProtoMsg(PAIR_CRED, "dde-cooperation", msg.str().c_str());
        return;
    }
    // 生成配对凭据并按对端地址持久化，然后推回发起端
    const QString cred = Util::genUUID().c_str();
    DaemonConfig::instance()->setPairCred(ip, cred);
    LOG << "pairing with " << ip.toStdString() << " accepted, push credential";
    co::Json msg;
    msg = {
        { "cred", cred.toStdString() },
        { "name", Util::getHostname() },
        { "ip", Util::getFirstIp() },
    };
    SendRpcService::instance()->createRpcSender("dde-cooperation", ip, UNI_RPC_PORT_BASE);
    SendRpcService::instance()->doSendProtoMsg(PAIR_CRED, "dde-cooperation", msg.str().c_str());
}
