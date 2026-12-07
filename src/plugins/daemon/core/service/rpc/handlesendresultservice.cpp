// SPDX-FileCopyrightText: 2023-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "handlesendresultservice.h"
#include "common/commonstruct.h"
#include "common/constant.h"
#include "service/ipc/sendipcservice.h"
#include "ipc/proto/chan.h"
#include "service/comshare.h"
#include "utils/config.h"
#include "service/rpc/sendrpcservice.h"

#include "co/co.h"

HandleSendResultService::HandleSendResultService(QObject *parent) : QObject (parent)
{

}

void HandleSendResultService::handleSendResultMsg(const QString appName, const QString msg)
{
    SendResult res;
    co::Json res_json;
    if (!res_json.parse_from(msg.toStdString().c_str())) {
        ELOG << "handleSendResultMsg parse SendResult error!!!!!!!!";
        return;
    }
    res.from_json(res_json);

    if (res.errorType < INVOKE_OK) {
        SendStatus st;
        st.type = static_cast<int32>(res.protocolType);
        st.status = res.errorType;
        st.msg = msg.toStdString();
        co::Json req = st.as_json();
        req.add_member("api", "Frontend.notifySendStatus");
        SendIpcService::instance()->handleSendToAllClient(req.str().c_str());
        return;
    }
    if (res.protocolType == LOGIN_INFO) {
        handleLogin(appName, res.data.c_str());
    }
}

void HandleSendResultService::handleLogin(const QString &appName, const QString &msg)
{
    co::Json res_json;
    UserLoginResultInfo res{};
    if (!res_json.parse_from(msg.toStdString())) {
        ELOG << "handleLogin parse SendResult error!!!!!!!! msg:" << msg.toStdString();
        // error by can not connect target IP address.
        res.result = false;
        res.appName = appName.toStdString();
    } else {
        res.from_json(res_json);
        if (res.result) {
            // TODO: save the target peer info into target's map
            fastring token = res.token;
            PeerInfo target_info = res.peer;
            Comshare::instance()->updateStatus(CURRENT_STATUS_TRAN_CONNECT);
            // login successful
            DaemonConfig::instance()->saveAuthed(token);
            SendRpcService::instance()->addPing(res.appName.c_str());
        } else if (res.pairing_pending) {
            // 首连配对已提交对端确认，等待对端回传配对凭据后自动重登录。
            // 这是中间态，不是连接失败：不下发 cbConnect，由 handlePairCred 回传结果。
            LOG << "login pending pairing at peer, appName = " << appName.toStdString();
        } else if (strcmp(res.token.c_str(), "Invalid auth code") == 0) {
            // 凭据失效（对端重置或重装）：清除本地配对凭据，下次连接重新走配对流程
            const QString peerIp = DaemonConfig::instance()->lastPeer(appName);
            if (!peerIp.isEmpty()) {
                DaemonConfig::instance()->clearPairCred(peerIp);
                WLOG << "stale pair credential cleared for " << peerIp.toStdString();
            }
        }
    }

    if (res.pairing_pending) {
        return;
    }

    co::Json req;
    //cbConnect {GenericResult}
    req = {
        { "id", 0 },
        { "result", res.result ? 1 : 0 },
        { "msg", res.appName },
        { "isself", true},
    };
    req.add_member("api", "Frontend.cbConnect");
    SendIpcService::instance()->handleSendToClient(appName, req.str().c_str());
}
