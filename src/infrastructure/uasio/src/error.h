// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef UASIO_ERROR_H
#define UASIO_ERROR_H

#include <string>
#include <system_error>

namespace uasio {

// 定义错误类别
class error_category_impl : public std::error_category {
public:
    const char* name() const noexcept override {
        return "uasio";
    }

    std::string message(int value) const override {
        switch (value) {
        case 1:
            return "操作已取消";
        case 2:
            return "连接已关闭";
        case 3:
            return "连接重置";
        case 4:
            return "连接中断";
        case 5:
            return "没有可用的缓冲区空间";
        case 6:
            return "已连接";
        case 7:
            return "未连接";
        case 8:
            return "连接被拒绝";
        case 9:
            return "网络不可达";
        case 10:
            return "主机不可达";
        case 11:
            return "访问被拒绝";
        case 12:
            return "错误的地址";
        case 13:
            return "操作正在进行中";
        case 14:
            return "错误的文件描述符";
        case 15:
            return "再次尝试";
        case 16:
            return "管道破裂";
        case 17:
            return "文件结束";
        case 18:
            return "无效参数";
        case 19:
            return "地址已在使用";
        case 20:
            return "操作将阻塞";
        case 21:
            return "内部错误";
        case 22:
            return "证书未找到";
        case 23:
            return "流被截断";
        case 24:
            return "证书验证失败";
        case 25:
            return "协议错误";
        case 26:
            return "握手失败";
        case 27:
            return "未指定的SSL错误";
        case 28:
            return "解密失败";
        case 29:
            return "操作超时";
        default:
            return "未知错误";
        }
    }
};

// 获取 uasio 错误类别单例
inline const std::error_category& error_category() {
    static error_category_impl instance;
    return instance;
}

// 错误代码定义
using error_code = std::error_code;

// 创建一个 uasio 错误代码
inline error_code make_error_code(int e) {
    return error_code(e, error_category());
}

// 兼容将已构造的 error_code 再传入 make_error_code 的代码
inline error_code make_error_code(const error_code& e) {
    return e;
}

// 定义常见错误
namespace ssl {
const std::error_category& ssl_category();
enum class error;
} // namespace ssl

namespace error {
    // 操作已取消
    static const error_code operation_aborted = make_error_code(1);
    // 连接已关闭
    static const error_code connection_closed = make_error_code(2);
    // 连接重置
    static const error_code connection_reset = make_error_code(3);
    // 连接中断
    static const error_code connection_aborted = make_error_code(4);
    // 没有可用的缓冲区空间
    static const error_code no_buffer_space = make_error_code(5);
    // 已连接
    static const error_code already_connected = make_error_code(6);
    // 未连接
    static const error_code not_connected = make_error_code(7);
    // 连接被拒绝
    static const error_code connection_refused = make_error_code(8);
    // 网络不可达
    static const error_code network_unreachable = make_error_code(9);
    // 主机不可达
    static const error_code host_unreachable = make_error_code(10);
    // 访问被拒绝
    static const error_code access_denied = make_error_code(11);
    // 错误的地址
    static const error_code bad_address = make_error_code(12);
    // 操作正在进行中
    static const error_code operation_in_progress = make_error_code(13);
    // 错误的文件描述符
    static const error_code bad_file_descriptor = make_error_code(14);
    // 再次尝试
    static const error_code try_again = make_error_code(15);
    // 管道破裂
    static const error_code broken_pipe = make_error_code(16);
    // 文件结束
    static const error_code eof = make_error_code(17);
    // 无效参数
    static const error_code invalid_argument = make_error_code(18);
    // 地址已在使用
    static const error_code address_in_use = make_error_code(19);
    // 操作将阻塞
    static const error_code would_block = make_error_code(20);
    // 内部错误
    static const error_code internal_error = make_error_code(21);
    // 证书未找到
    static const error_code certificate_not_found = make_error_code(22);
    // 流被截断
    static const error_code stream_truncated = make_error_code(23);
    // 证书验证失败
    static const error_code certificate_verification_failed = make_error_code(24);
    // 协议错误
    static const error_code protocol_error = make_error_code(25);
    // 握手失败
    static const error_code handshake_failed = make_error_code(26);
    // 未指定的SSL错误
    static const error_code unspecified_ssl_error = make_error_code(27);
    // 解密失败
    static const error_code decryption_failed = make_error_code(28);
    // 操作超时
    static const error_code timed_out = make_error_code(29);

    inline const std::error_category& get_ssl_category() {
        return ssl::ssl_category();
    }
}

namespace ssl {
inline bool operator==(const std::error_code& ec, error e) {
    return ec.category() == ssl_category() && ec.value() == static_cast<int>(e);
}
inline bool operator!=(const std::error_code& ec, error e) {
    return !(ec == e);
}
} // namespace ssl

inline const std::error_category& get_ssl_category() {
    return ssl::ssl_category();
}

} // namespace uasio

// Compatibility with asio's error-code constants, which are plain integers.
inline bool operator==(const std::error_code& ec, int value) {
    return ec.value() == value;
}
inline bool operator!=(const std::error_code& ec, int value) {
    return ec.value() != value;
}
inline bool operator==(int value, const std::error_code& ec) {
    return ec.value() == value;
}
inline bool operator!=(int value, const std::error_code& ec) {
    return ec.value() != value;
}

#endif // UASIO_ERROR_H 