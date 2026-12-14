// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef UASIO_SSL_STREAM_IMPL_H
#define UASIO_SSL_STREAM_IMPL_H

#include "stream.h"
#include "context.h"
#include "context_impl.h"
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/bio.h>
#include <cstring>
#include <cstdio>
#include <atomic>
#include <deque>
#include <functional>
#include <mutex>

namespace uasio {
namespace ssl {

// Maximum size of one TLS record plus protocol overhead. Reading and draining
// the BIO in 4 KB pieces forced several syscalls per record and capped bulk
// throughput; use a full record sized buffer instead.
constexpr std::size_t encrypted_buffer_size = 16 * 1024 + 2048;

// SSL流内部实现
class stream_impl {
public:
    // 构造函数
    stream_impl(context& ctx) 
        : ssl_(nullptr), bio_read_(nullptr), bio_write_(nullptr) {
        
        // 获取SSL上下文
        if (!ctx.native_handle()) return;
        
        // 创建SSL对象
        ssl_ = SSL_new(ctx.native_handle()->native_handle());
        if (!ssl_) return;
        
        // 创建BIO对象
        bio_read_ = BIO_new(BIO_s_mem());
        bio_write_ = BIO_new(BIO_s_mem());
        if (!bio_read_ || !bio_write_) {
            if (ssl_) {
                SSL_free(ssl_);
                ssl_ = nullptr;
            }
            if (bio_read_) {
                BIO_free(bio_read_);
                bio_read_ = nullptr;
            }
            if (bio_write_) {
                BIO_free(bio_write_);
                bio_write_ = nullptr;
            }
            return;
        }
        
        // 设置BIO
        SSL_set_bio(ssl_, bio_read_, bio_write_);
    }
    
    // 析构函数
    ~stream_impl() {
        if (ssl_) {
            // SSL_free会自动释放关联的BIO
            SSL_free(ssl_);
            ssl_ = nullptr;
            bio_read_ = nullptr; // 已被SSL_free释放
            bio_write_ = nullptr; // 已被SSL_free释放
        }
    }
    
    // 获取SSL对象
    SSL* native_handle() {
        return ssl_;
    }
    
    // 获取SSL对象（const版本）
    const SSL* native_handle() const {
        return ssl_;
    }
    
    // 执行握手
    bool handshake(handshake_type type, error_code& ec) {
        ec = error_code();
        
        if (!ssl_) {
            ec = uasio::make_error_code(uasio::error::internal_error);
            return false;
        }
        
        // 根据类型执行握手
        int result = (type == handshake_type::client) ? 
                      SSL_connect(ssl_) : SSL_accept(ssl_);
        
        if (result <= 0) {
            int ssl_error = SSL_get_error(ssl_, result);
            
            if (ssl_error == SSL_ERROR_WANT_READ || ssl_error == SSL_ERROR_WANT_WRITE) {
                // 需要更多数据，稍后重试
                ec = uasio::make_error_code(ssl_error == SSL_ERROR_WANT_READ ? 
                                       uasio::error::operation_in_progress : uasio::error::would_block);
                return false;
            }
            
            // 握手失败
            ec = convert_ssl_error(ssl_error);
            return false;
        }
        
        return true;
    }
    
    // 关闭SSL连接
    bool shutdown(error_code& ec) {
        ec = error_code();
        
        if (!ssl_) {
            ec = uasio::make_error_code(uasio::error::internal_error);
            return false;
        }
        
        int result = SSL_shutdown(ssl_);
        
        if (result < 0) {
            int ssl_error = SSL_get_error(ssl_, result);
            
            if (ssl_error == SSL_ERROR_WANT_READ || ssl_error == SSL_ERROR_WANT_WRITE) {
                // 需要更多数据，稍后重试
                ec = uasio::make_error_code(ssl_error == SSL_ERROR_WANT_READ ? 
                                       uasio::error::operation_in_progress : uasio::error::would_block);
                return false;
            }
            
            // 关闭失败
            ec = convert_ssl_error(ssl_error);
            return false;
        }
        
        // 如果返回0，表示关闭还未完成（只有一个方向已关闭）
        // 如果返回1，表示已完全关闭
        return (result == 1);
    }
    
    // 写入数据到SSL
    std::size_t write(const void* data, std::size_t size, error_code& ec) {
        ec = error_code();
        
        if (!ssl_ || !data || size == 0) {
            ec = uasio::make_error_code(uasio::error::invalid_argument);
            return 0;
        }
        
        int result = SSL_write(ssl_, data, static_cast<int>(size));
        
        if (result <= 0) {
            int ssl_error = SSL_get_error(ssl_, result);
            
            if (ssl_error == SSL_ERROR_WANT_READ || ssl_error == SSL_ERROR_WANT_WRITE) {
                // 需要更多数据，稍后重试
                ec = uasio::make_error_code(ssl_error == SSL_ERROR_WANT_READ ? 
                                       uasio::error::operation_in_progress : uasio::error::would_block);
                return 0;
            }
            
            // 写入失败
            ec = convert_ssl_error(ssl_error);
            return 0;
        }
        
        return static_cast<std::size_t>(result);
    }
    
    // 从SSL读取数据
    std::size_t read(void* data, std::size_t max_size, error_code& ec) {
        ec = error_code();
        
        if (!ssl_ || !data || max_size == 0) {
            ec = uasio::make_error_code(uasio::error::invalid_argument);
            return 0;
        }
        
        int result = SSL_read(ssl_, data, static_cast<int>(max_size));
        
        if (result <= 0) {
            int ssl_error = SSL_get_error(ssl_, result);
            
            if (ssl_error == SSL_ERROR_WANT_READ || ssl_error == SSL_ERROR_WANT_WRITE) {
                // 需要更多数据，稍后重试
                ec = uasio::make_error_code(ssl_error == SSL_ERROR_WANT_READ ? 
                                       uasio::error::operation_in_progress : uasio::error::would_block);
                return 0;
            }
            
            // 读取失败
            ec = convert_ssl_error(ssl_error);
            return 0;
        }
        
        return static_cast<std::size_t>(result);
    }
    
    // 向BIO写入数据（从网络读取的加密数据）
    std::size_t write_encrypted_data(const void* data, std::size_t size, error_code& ec) {
        ec = error_code();
        
        if (!ssl_ || !bio_read_ || !data || size == 0) {
            ec = uasio::make_error_code(uasio::error::invalid_argument);
            return 0;
        }
        
        int result = BIO_write(bio_read_, data, static_cast<int>(size));
        
        if (result <= 0) {
            if (BIO_should_retry(bio_read_)) {
                ec = uasio::make_error_code(uasio::error::would_block);
                return 0;
            }
            
            ec = uasio::make_error_code(uasio::error::protocol_error);
            return 0;
        }
        
        return static_cast<std::size_t>(result);
    }
    
    // 从BIO读取数据（要发送到网络的加密数据）
    std::size_t read_encrypted_data(void* data, std::size_t max_size, error_code& ec) {
        ec = error_code();
        
        if (!ssl_ || !bio_write_ || !data || max_size == 0) {
            ec = uasio::make_error_code(uasio::error::invalid_argument);
            return 0;
        }
        
        int result = BIO_read(bio_write_, data, static_cast<int>(max_size));
        
        if (result <= 0) {
            if (BIO_should_retry(bio_write_)) {
                ec = uasio::make_error_code(uasio::error::would_block);
                return 0;
            }
            
            ec = uasio::make_error_code(uasio::error::protocol_error);
            return 0;
        }
        
        return static_cast<std::size_t>(result);
    }
    
    // 获取BIO中可读取的字节数
    std::size_t available_bytes() const {
        if (!ssl_ || !bio_write_) {
            return 0;
        }
        
        return static_cast<std::size_t>(BIO_ctrl_pending(bio_write_));
    }
    
    // 获取SSL会话信息
    std::string get_session_info() const {
        if (!ssl_) {
            return "";
        }
        
        std::string info;
        
        // 获取SSL版本
        const char* version = SSL_get_version(ssl_);
        if (version) {
            info += "版本: ";
            info += version;
            info += "\n";
        }
        
        // 获取加密算法
        const char* cipher = SSL_get_cipher_name(ssl_);
        if (cipher) {
            info += "加密算法: ";
            info += cipher;
            info += "\n";
        }
        
        // 获取密钥交换算法
        const char* kx = SSL_get_cipher_version(ssl_);
        if (kx) {
            info += "密钥交换: ";
            info += kx;
            info += "\n";
        }
        
        return info;
    }
    
    // 获取对端证书信息
    std::string get_peer_certificate_info() const {
        if (!ssl_) {
            return "";
        }
        
        // 获取对端证书
        X509* cert = SSL_get_peer_certificate(ssl_);
        if (!cert) {
            return "无对端证书";
        }
        
        // 获取证书信息
        std::string info;
        
        // 获取主题
        char subject[256] = {0};
        X509_NAME* subject_name = X509_get_subject_name(cert);
        if (subject_name) {
            X509_NAME_oneline(subject_name, subject, sizeof(subject) - 1);
            info += "主题: ";
            info += subject;
            info += "\n";
        }
        
        // 获取颁发者
        char issuer[256] = {0};
        X509_NAME* issuer_name = X509_get_issuer_name(cert);
        if (issuer_name) {
            X509_NAME_oneline(issuer_name, issuer, sizeof(issuer) - 1);
            info += "颁发者: ";
            info += issuer;
            info += "\n";
        }
        
        // 获取有效期
        ASN1_TIME* not_before = X509_get_notBefore(cert);
        ASN1_TIME* not_after = X509_get_notAfter(cert);
        
        if (not_before && not_after) {
            char before_str[128] = {0};
            char after_str[128] = {0};
            
            // 格式化有效期开始时间
            BIO* bio = BIO_new(BIO_s_mem());
            if (bio) {
                ASN1_TIME_print(bio, not_before);
                BIO_read(bio, before_str, sizeof(before_str) - 1);
                BIO_free(bio);
            }
            
            bio = BIO_new(BIO_s_mem());
            if (bio) {
                ASN1_TIME_print(bio, not_after);
                BIO_read(bio, after_str, sizeof(after_str) - 1);
                BIO_free(bio);
            }
            
            info += "有效期: 从 ";
            info += before_str;
            info += " 到 ";
            info += after_str;
            info += "\n";
        }
        
        // 释放证书
        X509_free(cert);
        
        return info;
    }

    // Register a flush caller. Returns true when the caller owns the drain and
    // must call take_flush_waiters() eventually.
    bool enqueue_flush(std::function<void(const error_code&)> waiter)
    {
        std::lock_guard<std::mutex> lock(flush_mutex);
        flush_waiters.push_back(std::move(waiter));
        if (flushing)
            return false;
        flushing = true;
        return true;
    }

    // Finish the active drain. Every queued caller is resumed by the caller of
    // this method after the lock is released.
    std::deque<std::function<void(const error_code&)>> take_flush_waiters()
    {
        std::deque<std::function<void(const error_code&)>> waiters;
        std::lock_guard<std::mutex> lock(flush_mutex);
        waiters.swap(flush_waiters);
        flushing = false;
        return waiters;
    }
    
    // Serializes every SSL_* call with its BIO drain. The barrier sessions use
    // one stream from several threads (a reader plus input/clipboard/keepalive
    // writers) and an SSL object is not safe for concurrent use: an SSL_read
    // that needs to write (TLS 1.3 post-handshake messages) can interleave TLS
    // records with an SSL_write and corrupt the stream on both ends. Blocking
    // socket waits happen outside this lock.
    std::mutex ssl_mutex;

private:
    // 将OpenSSL错误码转换为SSL错误
    error_code convert_ssl_error(int ssl_error) const {
        unsigned long err = ERR_get_error();
        
        if (err == 0) {
            // 没有特定错误
            switch (ssl_error) {
                case SSL_ERROR_ZERO_RETURN:
                    // Clean close_notify: asio reports EOF, not an error.
                    return uasio::make_error_code(uasio::error::eof);
                    
                case SSL_ERROR_WANT_READ:
                    return uasio::make_error_code(uasio::error::operation_in_progress);
                    
                case SSL_ERROR_WANT_WRITE:
                    return uasio::make_error_code(uasio::error::would_block);
                    
                case SSL_ERROR_WANT_CONNECT:
                case SSL_ERROR_WANT_ACCEPT:
                    return uasio::make_error_code(uasio::error::operation_in_progress);
                    
                case SSL_ERROR_SYSCALL:
                    // OpenSSL leaves ERR empty when the transport was closed
                    // without close_notify; that is an orderly EOF for the
                    // stream consumer, not a certificate problem.
                    return uasio::make_error_code(uasio::error::eof);
                    
                case SSL_ERROR_SSL:
                    return uasio::make_error_code(uasio::error::protocol_error);
                    
                default:
                    if (X509_V_ERR_CERT_HAS_EXPIRED == err) {
                        return uasio::make_error_code(uasio::error::certificate_verification_failed);
                    } else {
                        return uasio::make_error_code(uasio::error::unspecified_ssl_error);
                    }
            }
        } else {
            // 有特定OpenSSL错误
            char text[256] = {};
            ERR_error_string_n(err, text, sizeof(text));
            std::fprintf(stderr, "[uasio] ssl error: %s (ssl_error=%d)\n", text,
                         ssl_error);
            return uasio::make_error_code(uasio::error::unspecified_ssl_error);
        }
    }
    
    // SSL对象
    SSL* ssl_;
    
    // BIO对象
    BIO* bio_read_;  // 用于读取
    BIO* bio_write_; // 用于写入

    // Serializes draining of the write BIO. SSL_read may produce output too,
    // so a read completion must not start a second flush while a write flush
    // still owns the pending bytes.
    std::mutex flush_mutex;
    bool flushing {false};
    std::deque<std::function<void(const error_code&)>> flush_waiters;
};

// stream 模板类实现

template <typename Stream>
inline stream<Stream>::stream(io_context& io_context, context& ctx)
    : next_layer_(io_context), impl_(std::make_shared<stream_impl>(ctx))
{
}

template <typename Stream>
inline stream<Stream>::~stream() = default;

template <typename Stream>
inline error_code stream<Stream>::flush_encrypted_sync()
{
    char buf[encrypted_buffer_size];
    while (impl_->available_bytes() > 0) {
        error_code ec;
        std::size_t n = impl_->read_encrypted_data(buf, sizeof(buf), ec);
        if (ec)
            return ec;
        if (n == 0)
            break;

        std::size_t offset = 0;
        while (offset < n) {
            error_code send_ec;
            std::size_t sent = next_layer_.send(buf + offset, n - offset, send_ec);
            if (send_ec)
                return send_ec;
            if (sent == 0)
                return uasio::make_error_code(uasio::error::broken_pipe);
            offset += sent;
        }
    }
    return error_code();
}

template <typename Stream>
template <typename FlushHandler>
inline void stream<Stream>::async_flush_encrypted(FlushHandler&& handler)
{
    using HandlerType = std::decay_t<FlushHandler>;
    auto h = std::make_shared<HandlerType>(std::forward<FlushHandler>(handler));

    // Queue this caller behind any active drain. Draining the BIO from two
    // state machines at once (SSL_write and SSL_read both produce output)
    // would interleave TLS records and corrupt the stream.
    const bool start = impl_->enqueue_flush([h](const error_code& ec) { (*h)(ec); });
    if (start)
        drain_encrypted();
}

template <typename Stream>
inline void stream<Stream>::finish_encrypted_flush(const error_code& ec)
{
    auto waiters = impl_->take_flush_waiters();
    for (auto& waiter : waiters)
        waiter(ec);
}

template <typename Stream>
inline void stream<Stream>::drain_encrypted()
{
    // The underlying send may accept only part of the buffer. Track how much
    // of the current BIO read has already been written: a short send must not
    // drop the tail, or the receiver sees a truncated TLS record followed by
    // the next record and fails with a bad-record/decryption error.
    auto buf = std::make_shared<std::array<char, encrypted_buffer_size>>();
    auto offset = std::make_shared<std::size_t>(0);
    auto pending = std::make_shared<std::size_t>(0);

    struct State {
        std::function<void()> step;
    };
    auto st = std::make_shared<State>();
    st->step = [this, buf, offset, pending, wst = std::weak_ptr<State>(st)]() {
        auto state = wst.lock();
        if (!state)
            return;

        if (*offset >= *pending) {
            *offset = 0;
            *pending = 0;

            if (impl_->available_bytes() == 0) {
                finish_encrypted_flush(error_code());
                return;
            }

            error_code ec;
            std::size_t n = impl_->read_encrypted_data(buf->data(), buf->size(), ec);
            if (ec == uasio::make_error_code(uasio::error::would_block) || n == 0) {
                finish_encrypted_flush(error_code());
                return;
            }
            if (ec) {
                finish_encrypted_flush(ec);
                return;
            }
            *pending = n;
        }

        next_layer_.async_send(buf->data() + *offset, *pending - *offset,
            [this, offset, pending, state](const error_code& ec2, std::size_t sent) mutable {
                if (ec2) {
                    finish_encrypted_flush(ec2);
                    return;
                }
                // A zero-byte completion without an error means the transport
                // made no progress; fail instead of retrying forever.
                if (sent == 0) {
                    finish_encrypted_flush(uasio::make_error_code(uasio::error::broken_pipe));
                    return;
                }
                *offset += sent;
                state->step();
            });
    };
    st->step();
}

template <typename Stream>
inline typename stream<Stream>::next_layer_type& stream<Stream>::next_layer() {
    return next_layer_;
}

template <typename Stream>
inline const typename stream<Stream>::next_layer_type& stream<Stream>::next_layer() const {
    return next_layer_;
}

template <typename Stream>
inline SSL* stream<Stream>::native_handle() noexcept {
    return impl_ ? impl_->native_handle() : nullptr;
}

template <typename Stream>
inline const SSL* stream<Stream>::native_handle() const noexcept {
    return impl_ ? impl_->native_handle() : nullptr;
}

template <typename Stream>
inline void stream<Stream>::handshake(handshake_type type, error_code& ec) {
    // 先确保底层连接建立
    if (!next_layer_.is_open()) {
        ec = uasio::make_error_code(uasio::error::not_connected);
        return;
    }
    
    for (;;) {
        ec.clear();
        bool done = impl_->handshake(type, ec);

        // 发送 SSL 产生的数据
        error_code flush_ec = flush_encrypted_sync();
        if (flush_ec) {
            ec = flush_ec;
            return;
        }

        if (done) {
            ec.clear();
            return;
        }

        if (wants_io(ec)) {
            // WANT_WRITE: 输出已发送，直接重试
            if (ec == uasio::make_error_code(uasio::error::would_block))
                continue;

            // WANT_READ: 阻塞等待对端数据（底层 socket 模拟阻塞语义）
            char inbuf[encrypted_buffer_size];
            error_code read_ec;
            std::size_t bytes_received = next_layer_.receive(inbuf, sizeof(inbuf), read_ec);
            if (read_ec) {
                ec = read_ec;
                return;
            }
            if (bytes_received == 0) {
                ec = uasio::make_error_code(uasio::error::eof);
                return;
            }

            error_code bio_ec;
            impl_->write_encrypted_data(inbuf, bytes_received, bio_ec);
            if (bio_ec) {
                ec = bio_ec;
                return;
            }
            continue;
        }

        return;
    }
}

template <typename Stream>
template <typename HandshakeHandler>
inline void stream<Stream>::async_handshake(handshake_type type, HandshakeHandler&& handler) {
    using HandlerType = std::decay_t<HandshakeHandler>;
    auto h = std::make_shared<HandlerType>(std::forward<HandshakeHandler>(handler));

    if (!next_layer_.is_open()) {
        io_context& ioc = next_layer_.get_io_context();
        ioc.post([h]() mutable {
            (*h)(uasio::make_error_code(uasio::error::not_connected));
        });
        return;
    }

    auto inbuf = std::make_shared<std::array<char, encrypted_buffer_size>>();

    struct State {
        std::function<void()> step;
    };
    auto st = std::make_shared<State>();
    st->step = [this, type, h, inbuf, wst = std::weak_ptr<State>(st)]() {
        auto state = wst.lock();
        if (!state)
            return;

        error_code ec;
        bool done = impl_->handshake(type, ec);

        async_flush_encrypted([this, done, ec, h, inbuf, state](const error_code& flush_ec) mutable {
            if (flush_ec) {
                (*h)(flush_ec);
                return;
            }

            if (done) {
                (*h)(error_code());
                return;
            }

            if (!wants_io(ec)) {
                (*h)(ec);
                return;
            }

            if (ec == uasio::make_error_code(uasio::error::would_block)) {
                state->step();
                return;
            }

            next_layer_.async_receive(inbuf->data(), inbuf->size(),
                [this, h, inbuf, state](const error_code& rec_ec, std::size_t n) mutable {
                    error_code bio_ec = rec_ec;
                    if (!bio_ec && n > 0)
                        impl_->write_encrypted_data(inbuf->data(), n, bio_ec);
                    if (bio_ec) {
                        (*h)(bio_ec);
                        return;
                    }
                    state->step();
                });
        });
    };
    st->step();
}

template <typename Stream>
inline void stream<Stream>::shutdown(error_code& ec) {
    // 确保底层连接建立
    if (!next_layer_.is_open()) {
        ec = uasio::make_error_code(uasio::error::not_connected);
        return;
    }
    
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(impl_->ssl_mutex);
            ec.clear();
            impl_->shutdown(ec);

            error_code flush_ec = flush_encrypted_sync();
            if (flush_ec) {
                ec = flush_ec;
                return;
            }

            if (!ec)
                return;

            if (!wants_io(ec))
                return;

            if (ec == uasio::make_error_code(uasio::error::would_block))
                continue;
        }

        char inbuf[encrypted_buffer_size];
        error_code read_ec;
        std::size_t bytes_received = next_layer_.receive(inbuf, sizeof(inbuf), read_ec);
        if (read_ec) {
            ec = read_ec;
            return;
        }
        if (bytes_received == 0) {
            ec = uasio::make_error_code(uasio::error::eof);
            return;
        }

        std::lock_guard<std::mutex> lock(impl_->ssl_mutex);
        error_code bio_ec;
        impl_->write_encrypted_data(inbuf, bytes_received, bio_ec);
        if (bio_ec) {
            ec = bio_ec;
            return;
        }
    }
}

template <typename Stream>
template <typename ShutdownHandler>
inline void stream<Stream>::async_shutdown(ShutdownHandler&& handler) {
    using HandlerType = std::decay_t<ShutdownHandler>;
    auto h = std::make_shared<HandlerType>(std::forward<ShutdownHandler>(handler));

    if (!next_layer_.is_open()) {
        io_context& ioc = next_layer_.get_io_context();
        ioc.post([h]() mutable {
            (*h)(uasio::make_error_code(uasio::error::not_connected));
        });
        return;
    }

    auto inbuf = std::make_shared<std::array<char, encrypted_buffer_size>>();

    struct State {
        std::function<void()> step;
    };
    auto st = std::make_shared<State>();
    st->step = [this, h, inbuf, wst = std::weak_ptr<State>(st)]() {
        auto state = wst.lock();
        if (!state)
            return;

        error_code ec;
        bool done = impl_->shutdown(ec);

        async_flush_encrypted([this, done, ec, h, inbuf, state](const error_code& flush_ec) mutable {
            if (flush_ec) {
                (*h)(flush_ec);
                return;
            }

            if (done || !ec) {
                (*h)(error_code());
                return;
            }

            if (!wants_io(ec)) {
                (*h)(ec);
                return;
            }

            if (ec == uasio::make_error_code(uasio::error::would_block)) {
                state->step();
                return;
            }

            next_layer_.async_receive(inbuf->data(), inbuf->size(),
                [this, h, inbuf, state](const error_code& rec_ec, std::size_t n) mutable {
                    error_code bio_ec = rec_ec;
                    if (!bio_ec && n > 0)
                        impl_->write_encrypted_data(inbuf->data(), n, bio_ec);
                    if (bio_ec) {
                        (*h)(bio_ec);
                        return;
                    }
                    state->step();
                });
        });
    };
    st->step();
}

template <typename Stream>
inline std::size_t stream<Stream>::write_some(const void* data, std::size_t size, error_code& ec) {
    // 确保底层连接建立
    if (!next_layer_.is_open()) {
        ec = uasio::make_error_code(uasio::error::not_connected);
        return 0;
    }
    
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(impl_->ssl_mutex);
            ec.clear();
            std::size_t bytes_written = impl_->write(data, size, ec);

            error_code flush_ec = flush_encrypted_sync();
            if (flush_ec) {
                ec = flush_ec;
                return 0;
            }

            if (!ec)
                return bytes_written;

            if (!wants_io(ec))
                return 0;

            if (ec == uasio::make_error_code(uasio::error::would_block))
                continue;
        }

        char inbuf[encrypted_buffer_size];
        error_code read_ec;
        std::size_t bytes_received = next_layer_.receive(inbuf, sizeof(inbuf), read_ec);
        if (read_ec) {
            ec = read_ec;
            return 0;
        }
        if (bytes_received == 0) {
            ec = uasio::make_error_code(uasio::error::eof);
            return 0;
        }

        std::lock_guard<std::mutex> lock(impl_->ssl_mutex);
        error_code bio_ec;
        impl_->write_encrypted_data(inbuf, bytes_received, bio_ec);
        if (bio_ec) {
            ec = bio_ec;
            return 0;
        }
    }
}

template <typename Stream>
inline std::size_t stream<Stream>::write_some(const const_buffer& buffer, error_code& ec) {
    return write_some(buffer.data(), buffer.size(), ec);
}

template <typename Stream>
template <typename WriteHandler>
inline void stream<Stream>::async_write_some(const void* data, std::size_t size, WriteHandler&& handler) {
    using HandlerType = std::decay_t<WriteHandler>;
    auto h = std::make_shared<HandlerType>(std::forward<WriteHandler>(handler));

    if (!next_layer_.is_open()) {
        io_context& ioc = next_layer_.get_io_context();
        ioc.post([h]() mutable {
            (*h)(uasio::make_error_code(uasio::error::not_connected), 0);
        });
        return;
    }

    auto inbuf = std::make_shared<std::array<char, encrypted_buffer_size>>();

    struct State {
        std::function<void()> step;
    };
    auto st = std::make_shared<State>();
    st->step = [this, data, size, h, inbuf, wst = std::weak_ptr<State>(st)]() {
        auto state = wst.lock();
        if (!state)
            return;

        error_code ec;
        std::size_t bytes_written = impl_->write(data, size, ec);

        async_flush_encrypted([this, bytes_written, ec, h, inbuf, state](const error_code& flush_ec) mutable {
            if (flush_ec) {
                (*h)(flush_ec, 0);
                return;
            }

            if (!ec) {
                (*h)(error_code(), bytes_written);
                return;
            }

            if (!wants_io(ec)) {
                (*h)(ec, 0);
                return;
            }

            if (ec == uasio::make_error_code(uasio::error::would_block)) {
                state->step();
                return;
            }

            next_layer_.async_receive(inbuf->data(), inbuf->size(),
                [this, h, inbuf, state](const error_code& rec_ec, std::size_t n) mutable {
                    error_code bio_ec = rec_ec;
                    if (!bio_ec && n > 0)
                        impl_->write_encrypted_data(inbuf->data(), n, bio_ec);
                    if (bio_ec) {
                        (*h)(bio_ec, 0);
                        return;
                    }
                    state->step();
                });
        });
    };
    st->step();
}

template <typename Stream>
template <typename WriteHandler>
inline void stream<Stream>::async_write_some(const const_buffer& buffer, WriteHandler&& handler) {
    async_write_some(buffer.data(), buffer.size(), std::forward<WriteHandler>(handler));
}

template <typename Stream>
inline std::size_t stream<Stream>::read_some(void* data, std::size_t max_size, error_code& ec) {
    // 确保底层连接建立
    if (!next_layer_.is_open()) {
        ec = uasio::make_error_code(uasio::error::not_connected);
        return 0;
    }
    
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(impl_->ssl_mutex);
            ec.clear();
            std::size_t bytes_read = impl_->read(data, max_size, ec);

            error_code flush_ec = flush_encrypted_sync();
            if (flush_ec) {
                ec = flush_ec;
                return 0;
            }

            if (!ec)
                return bytes_read;

            if (!wants_io(ec))
                return 0;

            if (ec == uasio::make_error_code(uasio::error::would_block))
                continue;
        }

        char inbuf[encrypted_buffer_size];
        error_code read_ec;
        std::size_t bytes_received = next_layer_.receive(inbuf, sizeof(inbuf), read_ec);
        if (read_ec) {
            ec = read_ec;
            return 0;
        }
        if (bytes_received == 0) {
            ec = uasio::make_error_code(uasio::error::eof);
            return 0;
        }

        std::lock_guard<std::mutex> lock(impl_->ssl_mutex);
        error_code bio_ec;
        impl_->write_encrypted_data(inbuf, bytes_received, bio_ec);
        if (bio_ec) {
            ec = bio_ec;
            return 0;
        }
    }
}

template <typename Stream>
inline std::size_t stream<Stream>::read_some(const mutable_buffer& buffer, error_code& ec) {
    return read_some(buffer.data(), buffer.size(), ec);
}

template <typename Stream>
template <typename ReadHandler>
inline void stream<Stream>::async_read_some(void* data, std::size_t max_size, ReadHandler&& handler) {
    using HandlerType = std::decay_t<ReadHandler>;
    auto h = std::make_shared<HandlerType>(std::forward<ReadHandler>(handler));

    if (!next_layer_.is_open()) {
        io_context& ioc = next_layer_.get_io_context();
        ioc.post([h]() mutable {
            (*h)(uasio::make_error_code(uasio::error::not_connected), 0);
        });
        return;
    }

    auto inbuf = std::make_shared<std::array<char, encrypted_buffer_size>>();

    struct State {
        std::function<void()> step;
    };
    auto st = std::make_shared<State>();
    st->step = [this, data, max_size, h, inbuf, wst = std::weak_ptr<State>(st)]() {
        auto state = wst.lock();
        if (!state)
            return;

        error_code ec;
        std::size_t bytes_read = impl_->read(data, max_size, ec);

        async_flush_encrypted([this, bytes_read, ec, h, inbuf, state](const error_code& flush_ec) mutable {
            if (flush_ec) {
                (*h)(flush_ec, 0);
                return;
            }

            if (!ec) {
                (*h)(error_code(), bytes_read);
                return;
            }

            if (!wants_io(ec)) {
                (*h)(ec, 0);
                return;
            }

            if (ec == uasio::make_error_code(uasio::error::would_block)) {
                state->step();
                return;
            }

            next_layer_.async_receive(inbuf->data(), inbuf->size(),
                [this, h, inbuf, state](const error_code& rec_ec, std::size_t n) mutable {
                    error_code bio_ec = rec_ec;
                    if (!bio_ec && n > 0)
                        impl_->write_encrypted_data(inbuf->data(), n, bio_ec);
                    if (bio_ec) {
                        (*h)(bio_ec, 0);
                        return;
                    }
                    state->step();
                });
        });
    };
    st->step();
}

template <typename Stream>
template <typename ReadHandler>
inline void stream<Stream>::async_read_some(const mutable_buffer& buffer, ReadHandler&& handler) {
    async_read_some(buffer.data(), buffer.size(), std::forward<ReadHandler>(handler));
}

template <typename Stream>
inline std::string stream<Stream>::get_session_info() const {
    return impl_->get_session_info();
}

template <typename Stream>
inline std::string stream<Stream>::get_peer_certificate_info() const {
    return impl_->get_peer_certificate_info();
}

// 完整读写操作的实现

template <typename Stream>
inline std::size_t write(stream<Stream>& s, const const_buffer& buffer, error_code& ec) {
    std::size_t bytes_transferred = 0;
    std::size_t total_size = buffer.size();
    
    while (bytes_transferred < total_size) {
        std::size_t bytes = s.write_some(
            static_cast<const char*>(buffer.data()) + bytes_transferred,
            total_size - bytes_transferred, ec);
        
        if (ec && ec != uasio::make_error_code(uasio::error::eof))
            break;
            
        bytes_transferred += bytes;
        
        if (bytes == 0)
            break;
    }
    
    return bytes_transferred;
}

template <typename Stream, typename WriteHandler>
inline void async_write(stream<Stream>& s, const const_buffer& buffer, WriteHandler&& handler) {
    // 异步写入操作的具体实现将在stream.cpp中定义
    // 这里用一个简单的实现作为示例
    error_code ec;
    std::size_t bytes_written = write(s, buffer, ec);
    
    // 调用完成处理程序
    io_context& ioc = s.next_layer().get_io_context();
    ioc.post([handler = std::forward<WriteHandler>(handler), ec, bytes_written]() mutable {
        handler(ec, bytes_written);
    });
}

template <typename Stream>
inline std::size_t read(stream<Stream>& s, const mutable_buffer& buffer, error_code& ec) {
    std::size_t bytes_transferred = 0;
    std::size_t total_size = buffer.size();
    
    while (bytes_transferred < total_size) {
        std::size_t bytes = s.read_some(
            static_cast<char*>(buffer.data()) + bytes_transferred,
            total_size - bytes_transferred, ec);
        
        if (ec && ec != uasio::make_error_code(uasio::error::eof))
            break;
            
        bytes_transferred += bytes;
        
        if (bytes == 0)
            break;
    }
    
    return bytes_transferred;
}

template <typename Stream, typename ReadHandler>
inline void async_read(stream<Stream>& s, const mutable_buffer& buffer, ReadHandler&& handler) {
    // 异步读取操作的具体实现将在stream.cpp中定义
    // 这里用一个简单的实现作为示例
    error_code ec;
    std::size_t bytes_read = read(s, buffer, ec);
    
    // 调用完成处理程序
    io_context& ioc = s.next_layer().get_io_context();
    ioc.post([handler = std::forward<ReadHandler>(handler), ec, bytes_read]() mutable {
        handler(ec, bytes_read);
    });
}

} // namespace ssl
} // namespace uasio

#endif // UASIO_SSL_STREAM_IMPL_H 