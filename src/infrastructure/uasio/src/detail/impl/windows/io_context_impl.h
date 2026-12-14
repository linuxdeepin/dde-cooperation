// SPDX-FileCopyrightText: 2025-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef ASIO_DETAIL_IMPL_WINDOWS_IO_CONTEXT_IMPL_H
#define ASIO_DETAIL_IMPL_WINDOWS_IO_CONTEXT_IMPL_H

#include "../../io_context_impl.h"
#include <windows.h>

// rpcndr.h（随 <windows.h> 进来）里 `#define uuid_t UUID`，会把工程里
// FBE::uuid_t 之类的名字改成不存在的 FBE::UUID。这个别名对本工程没用，
// 就地清掉，避免后续被包含的头文件踩坑。
#ifdef uuid_t
#undef uuid_t
#endif

#include <atomic>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace asio {
namespace detail {
namespace windows_impl {

class io_context_impl : public asio::detail::io_context_impl {
public:
    io_context_impl();
    ~io_context_impl() override;
    
    // 实现基类接口
    void run() override;
    void stop() override;
    bool stopped() const noexcept override;
    void post(std::function<void()>&& handler) override;
    
private:
    void init_iocp();
    void cleanup_iocp();
    
    HANDLE iocp_;
    HANDLE event_;
    std::atomic<bool> stopped_;
    
    std::mutex mutex_;
    std::queue<std::function<void()>> work_queue_;
    
    std::vector<std::thread> threads_;
};

} // namespace windows_impl
} // namespace detail
} // namespace asio

#endif // ASIO_DETAIL_IMPL_WINDOWS_IO_CONTEXT_IMPL_H 