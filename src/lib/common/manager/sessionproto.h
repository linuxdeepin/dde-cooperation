// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SESSIONPROTO_H
#define SESSIONPROTO_H

#include <stdlib.h>
#include <string.h>
#include <memory>
#include <functional>

#ifndef PICOJSON_USE_INT64
#define PICOJSON_USE_INT64
#endif
#include "picojson/picojson.h"


#define SESSION_TCP_PORT  51616
#define WEB_TCP_PORT  SESSION_TCP_PORT + 2

// Maximum JSON payload accepted in one RPC frame. Large enough for transfer
// name lists while bounding per-message parse and allocation work.
inline constexpr int64_t SESSION_MAX_JSON_FRAME_SIZE = 1024 * 1024;

enum LoginStatus {
    LOGIN_SUCCESS = 666,
    LOGIN_DENIED = 444
};

enum CallResult {
    DO_SUCCESS,
    DO_FAILED
};

typedef enum dt_type_t {
    REQ_LOGIN = 1000,
    REQ_FREE_SPACE = 1001,
    REQ_TRANS_DATAS = 1002,
    REQ_TRANS_CANCLE = 1003,
    CAST_INFO = 1004,
    INFO_TRANS_COUNT = 1005,
} ComType;

typedef enum apply_flag_t {
    ASK_NEEDCONFIRM = 10,
    ASK_QUIET = 12,
    ASK_CANCELED = 14,
    DO_WAIT = 20,
    DO_DONE = 22,
    REPLY_ACCEPT = 30,
    REPLY_REJECT = 32,
} ApplyFlag;


struct SessionPeerIdentity {
    std::string sessionId;
    std::string remote;
    // TLS peer certificate fingerprint recorded at handshake time. Empty when
    // the message did not arrive over an authenticated network session.
    std::string certificateFingerprint;
};

using ExtenMessageHandler = std::function<bool(int32_t mask, const picojson::value &json_value,
                                              const SessionPeerIdentity &peer, std::string *res_msg)>;

struct LoginMessage {
    std::string name;
    std::string auth;
    // Empty/"pin" keeps pairing-PIN authentication; "pin-bound" sends a
    // channel-binding HMAC over both TLS certificate fingerprints instead of
    // the raw PIN; "cert" authenticates a peer whose TLS certificate
    // fingerprint is already trusted for the role.
    std::string method;
    // Nonce and HMAC proof for the pin-bound login exchange.
    std::string nonce;
    std::string proof;

    void from_json(const picojson::value& _x_) {
        name = _x_.get("name").to_str();
        auth = _x_.get("auth").to_str();
        method.clear();
        nonce.clear();
        proof.clear();
        if (_x_.contains("method")) {
            const auto &value = _x_.get("method");
            if (value.is<std::string>())
                method = value.get<std::string>();
        }
        if (_x_.contains("nonce")) {
            const auto &value = _x_.get("nonce");
            if (value.is<std::string>())
                nonce = value.get<std::string>();
        }
        if (_x_.contains("proof")) {
            const auto &value = _x_.get("proof");
            if (value.is<std::string>())
                proof = value.get<std::string>();
        }
    }

    picojson::value as_json() const {
        picojson::object obj;
        obj["name"] = picojson::value(name);
        obj["auth"] = picojson::value(auth);
        if (!method.empty())
            obj["method"] = picojson::value(method);
        if (!nonce.empty())
            obj["nonce"] = picojson::value(nonce);
        if (!proof.empty())
            obj["proof"] = picojson::value(proof);
        return picojson::value(obj);
    }
};

struct FreeSpaceMessage {
    int64_t total;
    int64_t free;

    void from_json(const picojson::value& _x_) {
        total = _x_.get("total").get<int64_t>();
        free = _x_.get("free").get<int64_t>();
    }

    picojson::value as_json() const {
        picojson::object obj;
        obj["total"] = picojson::value(total);
        obj["free"] = picojson::value(free);
        return picojson::value(obj);
    }
};

struct TransDataMessage {
    std::string id; // the file serve id.
    std::vector<std::string> names; // the file/dir name list
    std::string endpoint; // ip:port:token
    bool flag;  // request: dir or file;  response: ready to receive or error(not enough space)
    int64_t size;  // the space need, total folder size or all file size
    bool tunnel { false };  // the sender offers a reverse-tunnel endpoint
    std::string service;    // tunnel service id of the file server

    void from_json(const picojson::value& _x_) {
        id = _x_.get("id").to_str();
//        names = _x_.get("names").to_str();
        endpoint = _x_.get("token").to_str();
        flag = _x_.get("flag").get<bool>();
        size = _x_.get("size").get<int64_t>();

        // Old peers omit these fields and keep using the direct endpoint.
        tunnel = false;
        service.clear();
        if (_x_.contains("tunnel")) {
            const auto &value = _x_.get("tunnel");
            if (value.is<bool>())
                tunnel = value.get<bool>();
            else if (value.is<double>())
                tunnel = value.get<double>() != 0;
        }
        if (_x_.contains("service")) {
            const auto &value = _x_.get("service");
            if (value.is<std::string>())
                service = value.get<std::string>();
        }

        if (_x_.get("names").is<picojson::array>()) {
            const picojson::array &namesArr = _x_.get("names").get<picojson::array>();
            for (const auto &elem : namesArr) {
                if (elem.is<std::string>()) {
                    names.push_back(elem.get<std::string>());
                }
            }
        }
    }

    picojson::value as_json() const {
        picojson::object obj;
        obj["id"] = picojson::value(id);
        obj["token"] = picojson::value(endpoint);
        obj["flag"] = picojson::value(flag);
        obj["size"] = picojson::value(size);
        obj["tunnel"] = picojson::value(tunnel);
        obj["service"] = picojson::value(service);

        picojson::array namesArr;
        for (const auto &name : names) {
            namesArr.push_back(picojson::value(name));
        }
        obj["names"] = picojson::value(namesArr);
        return picojson::value(obj);
    }
};

struct TransCancelMessage {
    std::string id; // the file serve id.
    std::string name; // the file/dir name
    std::string reason; // user or io error

    void from_json(const picojson::value& _x_) {
        id = _x_.get("id").to_str();
        name = _x_.get("name").to_str();
        reason = _x_.get("reason").to_str();
    }

    picojson::value as_json() const {
        picojson::object obj;
        obj["id"] = picojson::value(id);
        obj["name"] = picojson::value(name);
        obj["reason"] = picojson::value(reason);
        return picojson::value(obj);
    }
};

struct ApplyMessage {
    int64_t flag {0};
    std::string  nick;
    std::string  host;
    int64_t port {0};
    std::string  fingerprint {""};
    bool tunnel { false };  // peer supports the reverse tunnel

    void from_json(const picojson::value& _x_) {
        flag = _x_.get("flag").get<int64_t>();
        nick = _x_.get("nick").to_str();
        host = _x_.get("selfIp").to_str();
        port = _x_.get("selfPort").get<int64_t>();
        if (_x_.contains("fingerprint"))
            fingerprint = _x_.get("fingerprint").to_str();
        else
            fingerprint = "";
        tunnel = false;
        if (_x_.contains("tunnel")) {
            // Old peers omit it; tolerate a numeric encoding as well so a
            // malformed field cannot trip picojson's type assertion.
            const auto &value = _x_.get("tunnel");
            if (value.is<bool>())
                tunnel = value.get<bool>();
            else if (value.is<double>())
                tunnel = value.get<double>() != 0;
        }
    }

    picojson::value as_json() const {
        picojson::object obj;
        obj["flag"] = picojson::value(flag);
        obj["nick"] = picojson::value(nick);
        obj["selfIp"] = picojson::value(host);
        obj["selfPort"] = picojson::value(port);
        obj["fingerprint"] = picojson::value(fingerprint);
        obj["tunnel"] = picojson::value(tunnel);
        return picojson::value(obj);
    }
};

struct MyInfoMessage {
    std::string nickname;
    std::string username;
    std::string hostname;
    std::string ipv4;
    std::string port;

    void from_json(const picojson::value& _x_) {
        nickname = _x_.get("nickname").to_str();
        username = _x_.get("username").to_str();
        hostname = _x_.get("hostname").to_str();
        ipv4 = _x_.get("ipv4").to_str();
        port = _x_.get("port").to_str();
    }

    picojson::value as_json() const {
        picojson::object obj;
        obj["nickname"] = picojson::value(nickname);
        obj["username"] = picojson::value(username);
        obj["hostname"] = picojson::value(hostname);
        obj["ipv4"] = picojson::value(ipv4);
        obj["port"] = picojson::value(port);
        return picojson::value(obj);
    }
};

#endif // SESSIONPROTO_H
