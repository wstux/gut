/*
 * The MIT License
 *
 * Copyright 2026 Chistyakov Alexander.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <poll.h>
#include <unistd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>

#include <cassert>
#include <algorithm>
#include <array>

#include "gut/details/retry_eintr.h"
#include "gut/details/filequeue/notifier.h"

namespace wstux {
namespace gut {
namespace details {
namespace fq {

notifier::notifier() noexcept
    : m_inotify_fd(-1)
    , m_handlers()
{
    m_inotify_fd = RETRY_EINTR(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    assert(m_inotify_fd >= 0);
}

notifier::~notifier() noexcept
{
    __GUT_CLOSE_FD(m_inotify_fd);
}

int notifier::add_watch(const std::string_view& path, uint32_t mask, void* p_this, callback_fn_t cb) noexcept
{
    if (! __GUT_IS_OPEN_FD(m_inotify_fd) || path.empty() || (cb == nullptr)) {
        return -1;
    }

    handlers_list::iterator free_slot = std::find_if(m_handlers.begin(), m_handlers.end(),
        [](const watch_callback& w) noexcept { return w.wd < 0; });
    if (free_slot == m_handlers.end()) {
        return -1;
    }

    const int wd = RETRY_EINTR(::inotify_add_watch(m_inotify_fd, path.data(), mask));
    if (wd >= 0) {
        assert(m_handlers.end() == std::find_if(m_handlers.begin(), m_handlers.end(),
            [wd](const watch_callback& w) noexcept { return w.wd == wd; }));
        free_slot->wd = wd;
        free_slot->p_this = p_this;
        free_slot->p_cb_fn = cb;
    }
    return wd;
}

/**
 *  \details    Reads variable-length struct inotify_event records into a 64 KiB
 *      aligned stack buffer until EAGAIN/EWOULDBLOCK is reached. Dispatches valid
 *      filename events to the matching watch callback and triggers skip_all() on
 *      IN_Q_OVERFLOW or read errors.
 */
bool notifier::fetch() noexcept
{
    if (! __GUT_IS_OPEN_FD(m_inotify_fd)) {
        return false;
    }

    constexpr size_t k_events_buffer_size = 64 * 1024;
    alignas(struct ::inotify_event) std::array<char, k_events_buffer_size> events_buffer;
    while (true) {
        const ssize_t length = ::read(m_inotify_fd, events_buffer.data(), events_buffer.size());
        if (length < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            skip_all();
            return false;
        }

        if (length == 0) {
            return false;
        }

        for (char* i = events_buffer.data(); i < events_buffer.data() + length; ) {
            struct ::inotify_event* p_event = reinterpret_cast<struct inotify_event*>(i);
            if (p_event->mask & IN_Q_OVERFLOW) {
                skip_all();
            } else if (p_event->wd >= 0) {
                handlers_list::iterator it = find_wd(p_event->wd);
                if (it != m_handlers.end() && p_event->len > 0) {
                    it->p_cb_fn(it->p_this, p_event->mask, std::string_view(p_event->name));
                }
            } else {
                skip_all();
            }
            i += __builtin_offsetof(struct inotify_event, name) + p_event->len;
        }
    }
    return true;
}

bool notifier::fetch(const size_t wait_ms) noexcept
{
    if (! wait(wait_ms)) {
        return false;
    }
    return fetch();
}

notifier::handlers_list::iterator notifier::find_wd(int wd) noexcept
{
    if (wd < 0) {
        return m_handlers.end();
    }
    for (handlers_list::iterator it = m_handlers.begin(); it != m_handlers.end(); ++it) {
        if (it->wd == wd) {
            return it;
        }
    }
    return m_handlers.end();
}

void notifier::remove_watch(int wd) noexcept
{
    if (! __GUT_IS_OPEN_FD(m_inotify_fd) || wd < 0) {
        return;
    }

    handlers_list::iterator it = find_wd(wd);
    if (it != m_handlers.end()) {
        it->wd = -1;
        it->p_this = nullptr;
        it->p_cb_fn = nullptr;
    }

    RETRY_EINTR(::inotify_rm_watch(m_inotify_fd, wd));
}

void notifier::skip_all() noexcept
{
    for (const watch_callback& w : m_handlers) {
        if (w.wd >= 0) {
            w.p_cb_fn(w.p_this, 0, std::string_view());
        }
    }
}

/**
 *  \details    First queries unread byte count via ::ioctl(..., FIONREAD) to avoid
 *      a blocking ::poll() syscall when events are already queued in the kernel
 *      buffer. If the buffer is empty and wait_ms > 0, blocks in ::poll() for up
 *      to wait_ms.
 */
bool notifier::wait(const size_t wait_ms) noexcept
{
    if (! __GUT_IS_OPEN_FD(m_inotify_fd)) {
        return false;
    }

    do {
        int events_count = -1;
        if (RETRY_EINTR(::ioctl(m_inotify_fd, FIONREAD, &events_count)) != 0) {
            return false;
        }

        if (events_count >= static_cast<int>(sizeof(struct ::inotify_event))) {
            break;
        }

        assert(events_count == 0);
        if (wait_ms == 0) {
            return false;
        }

        struct ::pollfd wt;
        wt.fd = m_inotify_fd;
        wt.events = POLLIN | POLLPRI;
        return (::poll(&wt, 1, wait_ms) >= 1);
    } while (false);
    return true;
}

} // namespace fq
} // namespace details
} // namespace gut
} // namespace wstux
