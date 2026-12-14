// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef UASIO_SSL_STREAM_H
#define UASIO_SSL_STREAM_H

#include "../error.h"
#include "../socket.h"
#include "../io_context.h"
#include "../buffer.h"
#include "context.h"
#include "error.h"
#include <array>
#include <string>
#include <memory>
#include <functional>

namespace uasio {
namespace ssl {

/**
 * @brief 握手类型枚举
 */
enum class handshake_type {
    client,  // 客户端握手
    server   // 服务器握手
};

/**
 * @brief 流基类，提供握手类型常量（兼容 asio::ssl::stream_base）
 */
struct stream_base {
    static constexpr handshake_type client = handshake_type::client;
    static constexpr handshake_type server = handshake_type::server;
};

// 前向声明
class stream_impl;

/**
 * @brief SSL流类
 * 
 * 提供SSL/TLS加密通信功能的流类，可以包装普通Socket以提供安全传输。
 * 
 * @tparam Stream 底层流类型，通常是Socket
 */
template <typename Stream>
class stream {
public:
    /// 底层流类型
    using next_layer_type = Stream;
    
    /**
     * @brief 构造函数
     * @param io_context IO上下文
     * @param ctx SSL上下文
     */
    explicit stream(io_context& io_context, context& ctx);
    
    /**
     * @brief 析构函数
     */
    ~stream();

    stream(const stream&) = delete;
    stream& operator=(const stream&) = delete;
    stream(stream&&) noexcept = default;
    stream& operator=(stream&&) noexcept = default;
    
    /**
     * @brief 获取底层流对象
     * @return 底层流对象的引用
     */
    next_layer_type& next_layer();
    
    /**
     * @brief 获取底层流对象（const版本）
     * @return 底层流对象的常量引用
     */
    const next_layer_type& next_layer() const;

    /**
     * @brief 获取底层 OpenSSL SSL 对象（用于吊销检查/证书指纹等）
     * @return SSL 对象指针，未初始化时为 nullptr
     */
    /// 定义放在 stream_impl.h 中：此处 stream_impl 仍是前向声明的不完整类型，
    /// 内联定义会在 Clang（Android NDK）上直接报 incomplete type。
    SSL* native_handle() noexcept;
    const SSL* native_handle() const noexcept;

    /**
     * @brief 获取执行器
     * @return 底层流的执行器
     */
    io_context::executor_type get_executor() noexcept {
        return next_layer_.get_executor();
    }

    /**
     * @brief 执行SSL握手
     * @param type 握手类型（客户端或服务器）
     * @param ec 错误代码
     */
    void handshake(handshake_type type, error_code& ec);
    
    /**
     * @brief 执行异步SSL握手
     * @param type 握手类型（客户端或服务器）
     * @param handler 握手完成回调函数，格式为void(error_code)
     */
    template <typename HandshakeHandler>
    void async_handshake(handshake_type type, HandshakeHandler&& handler);
    
    /**
     * @brief 优雅地关闭SSL连接
     * @param ec 错误代码
     */
    void shutdown(error_code& ec);
    
    /**
     * @brief 异步优雅地关闭SSL连接
     * @param handler 关闭完成回调函数，格式为void(error_code)
     */
    template <typename ShutdownHandler>
    void async_shutdown(ShutdownHandler&& handler);
    
    /**
     * @brief 发送数据
     * @param data 要发送的数据指针
     * @param size 数据大小
     * @param ec 错误代码
     * @return 实际发送的字节数
     */
    std::size_t write_some(const void* data, std::size_t size, error_code& ec);
    
    /**
     * @brief 发送缓冲区数据
     * @param buffer 要发送的缓冲区
     * @param ec 错误代码
     * @return 实际发送的字节数
     */
    std::size_t write_some(const const_buffer& buffer, error_code& ec);
    
    /**
     * @brief 异步发送数据
     * @param data 要发送的数据指针
     * @param size 数据大小
     * @param handler 发送完成回调函数，格式为void(error_code, std::size_t)
     */
    template <typename WriteHandler>
    void async_write_some(const void* data, std::size_t size, WriteHandler&& handler);
    
    /**
     * @brief 异步发送缓冲区数据
     * @param buffer 要发送的缓冲区
     * @param handler 发送完成回调函数，格式为void(error_code, std::size_t)
     */
    template <typename WriteHandler>
    void async_write_some(const const_buffer& buffer, WriteHandler&& handler);
    
    /**
     * @brief 接收数据
     * @param data 接收数据的缓冲区指针
     * @param max_size 缓冲区最大大小
     * @param ec 错误代码
     * @return 实际接收的字节数
     */
    std::size_t read_some(void* data, std::size_t max_size, error_code& ec);
    
    /**
     * @brief 接收数据到缓冲区
     * @param buffer 接收数据的缓冲区
     * @param ec 错误代码
     * @return 实际接收的字节数
     */
    std::size_t read_some(const mutable_buffer& buffer, error_code& ec);
    
    /**
     * @brief 异步接收数据
     * @param data 接收数据的缓冲区指针
     * @param max_size 缓冲区最大大小
     * @param handler 接收完成回调函数，格式为void(error_code, std::size_t)
     */
    template <typename ReadHandler>
    void async_read_some(void* data, std::size_t max_size, ReadHandler&& handler);
    
    /**
     * @brief 异步接收数据到缓冲区
     * @param buffer 接收数据的缓冲区
     * @param handler 接收完成回调函数，格式为void(error_code, std::size_t)
     */
    template <typename ReadHandler>
    void async_read_some(const mutable_buffer& buffer, ReadHandler&& handler);
    
    /**
     * @brief 获取SSL会话信息
     * @return SSL会话信息字符串
     */
    std::string get_session_info() const;
    
    /**
     * @brief 获取对端证书信息
     * @return 对端证书信息字符串
     */
    std::string get_peer_certificate_info() const;
    
private:
    /// Flush all pending encrypted output to the underlying socket.
    error_code flush_encrypted_sync();

    /// Async variant: flush pending encrypted output, then invoke handler.
    template <typename FlushHandler>
    void async_flush_encrypted(FlushHandler&& handler);

    /// Drain the write BIO. Only one drain may run per stream: SSL_read can
    /// also produce output (alerts, key updates) while a write flush is in
    /// flight, and two concurrent drains would interleave TLS records.
    void drain_encrypted();

    /// Complete the active drain and resume every queued flush caller.
    void finish_encrypted_flush(const error_code& ec);

    /// True when the error means "wait for more network data/output".
    static bool wants_io(const error_code& ec)
    {
        return ec == uasio::make_error_code(uasio::error::operation_in_progress)
            || ec == uasio::make_error_code(uasio::error::would_block);
    }

    // 底层流对象
    next_layer_type next_layer_;
    
    // SSL实现
    std::shared_ptr<stream_impl> impl_;
};

// 模板类外的标准实现

/**
 * @brief 完整发送操作，直到所有数据都被发送
 * @param s SSL流对象
 * @param buffer 要发送的缓冲区
 * @param ec 错误代码
 * @return 实际发送的字节数
 */
template <typename Stream>
std::size_t write(stream<Stream>& s, const const_buffer& buffer, error_code& ec);

/**
 * @brief 异步完整发送操作，直到所有数据都被发送
 * @param s SSL流对象
 * @param buffer 要发送的缓冲区
 * @param handler 发送完成回调函数，格式为void(error_code, std::size_t)
 */
template <typename Stream, typename WriteHandler>
void async_write(stream<Stream>& s, const const_buffer& buffer, WriteHandler&& handler);

/**
 * @brief 完整接收操作，直到接收指定大小的数据
 * @param s SSL流对象
 * @param buffer 接收数据的缓冲区
 * @param ec 错误代码
 * @return 实际接收的字节数
 */
template <typename Stream>
std::size_t read(stream<Stream>& s, const mutable_buffer& buffer, error_code& ec);

/**
 * @brief 异步完整接收操作，直到接收指定大小的数据
 * @param s SSL流对象
 * @param buffer 接收数据的缓冲区
 * @param handler 接收完成回调函数，格式为void(error_code, std::size_t)
 */
template <typename Stream, typename ReadHandler>
void async_read(stream<Stream>& s, const mutable_buffer& buffer, ReadHandler&& handler);

} // namespace ssl
} // namespace uasio

// 模板实现部分
#include "stream_impl.h"

#endif // UASIO_SSL_STREAM_H 