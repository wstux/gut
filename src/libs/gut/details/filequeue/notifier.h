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

#ifndef _LIBS_GUT_DETAILS_FILEQUEUE_NOTIFIER_H_
#define _LIBS_GUT_DETAILS_FILEQUEUE_NOTIFIER_H_

#include <array>
#include <functional>
#include <map>
#include <string_view>

namespace wstux {
namespace gut {
namespace details {
namespace fq {

/**
 *  \brief  RAII wrapper around Linux ::inotify for monitoring filesystem directory events.
 *
 *  \details    Tracks directory modifications (e.g., IN_MOVED_TO, IN_CREATE) across
 *      multiple watched directories using a single non-blocking ::inotify file
 *      descriptor and dispatches events to registered per-watch callbacks.
 *
 *      Watch capacity budget:
 *      - 1 root stage directory (nook_dir)
 *      - 4 cached primary tier directories
 *      - 4 * 16 = 64 cached active tier directories
 *      - Total: k_max_watches = 69 concurrent watch descriptors.
 *
 *  \warning    ::notifier instances are **not thread-safe** and must be synchronized
 *      externally if accessed from multiple threads.
 */
class notifier final
{
public:
    /// \brief  Callback signature invoked for each received ::inotify event.
    /// \param  p_this - opaque user context pointer passed to add_watch().
    /// \param  mask - bitmask of ::inotify event flags (e.g., IN_MOVED_TO, IN_CREATE).
    /// \param  name - relative filename associated with the event (may be empty for directory-level events).
    using callback_fn_t = void (*)(void* p_this, uint32_t mask, std::string_view name);

    // 1 root_dir + 4 primary_tier + (4 * 16) active_tier = 69 watchers
    static constexpr size_t k_max_watches = 1 + 4 + 4 * 16;

public:
    /// \brief  Initializes a new non-blocking, close-on-exec ::inotify instance.
    notifier() noexcept;

    /// \brief  Closes the underlying ::inotify file descriptor and removes all watches.
    ~notifier() noexcept;

    notifier(const notifier&) = delete;
    notifier& operator=(const notifier&) = delete;
    notifier(notifier&&) = delete;
    notifier& operator=(notifier&&) = delete;

    /// \brief  Registers a filesystem watch on path for events specified in mask.
    /// \param  path - directory path to monitor.
    /// \param  mask - bitmask of ::inotify flags (e.g., IN_MOVED_TO, IN_CREATE).
    /// \param  p_this - pointer to context for callback.
    /// \param  cb - callback invoked when matching events occur on this watch descriptor.
    /// \return A non-negative watch descriptor on success, or -1 on error.
    [[nodiscard]] int add_watch(const std::string_view& path, uint32_t mask, void* p_this, callback_fn_t cb) noexcept;

    /// \brief  Reads and dispatches all currently pending ::inotify events without blocking.
    /// \return true if at least one event was processed; false if no events were available or on error.
    bool fetch() noexcept;

    /// \brief  Waits up to wait_ms milliseconds for events, then reads and dispatches them.
    /// \param  wait_ms - maximum wait time in milliseconds (0 for non-blocking poll).
    /// \return true if events were received and dispatched; false on timeout or error.
    bool fetch(const size_t wait_ms) noexcept;

    /// \brief  Unregisters an active watch descriptor and removes its associated callback.
    /// \param  wd - watch descriptor previously returned by add_watch().
    void remove_watch(int wd) noexcept;

    /// \brief  Blocks in ::poll() until the ::inotify descriptor becomes readable or wait_ms elapses.
    /// \param  wait_ms - maximum wait time in milliseconds (0 for non-blocking poll).
    /// \return true if events are ready to be read via fetch(); false on timeout or signal interruption.
    [[nodiscard]] bool wait(const size_t wait_ms) noexcept;

private:
    struct watch_callback final
    {
        //void operator()(uint32_t mask, std::string_view name) const { p_cb_fn(p_this, mask, name); }

        int wd = -1;
        void* p_this = nullptr;
        callback_fn_t p_cb_fn = nullptr;
    };

    using handlers_list = std::array<watch_callback, k_max_watches>;

private:
    /// \brief  Locates the slot matching wd (wd >= 0), or returns end iterator.
    [[nodiscard]] handlers_list::iterator find_wd(int wd) noexcept;

    /// \brief  Drains and discards all unread events from the ::inotify buffer.
    void skip_all() noexcept;

private:
    int m_inotify_fd = -1;
    handlers_list m_handlers;
};

} // namespace fq
} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_FILEQUEUE_NOTIFIER_H_ */
