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

#include <time.h>

#include <cassert>
#include <atomic>
#include <thread>

#include "gut/details/logging.h"
#include "gut/details/filequeue/queue.h"

namespace wstux {
namespace gut {
namespace details {
namespace fq {
namespace {

/**
 *  \brief  Obtains the current active subdirectory from queue_head and creates a
 *      new locked entry inside it.
 */
[[nodiscard]] bool create_queue_item(entry& e, const std::string_view& name, head& queue_head)
{
    assert(! e.is_alive());
    tmp_dir::ptr p_active_dir = queue_head.get_active_dir(false);
    if (! p_active_dir) {
        return false;
    }

    return e.create(p_active_dir, name);
}

/**
 *  \brief  Returns a monotonic timestamp in milliseconds for elapsed-timeout tracking.
 */
[[nodiscard]] size_t monotime() noexcept
{
    struct ::timespec tv;
    if (::clock_gettime(CLOCK_MONOTONIC, &tv) == 0) {
        return static_cast<size_t>(tv.tv_sec);
    }

    return static_cast<size_t>(::time(nullptr));
}

/**
 *  \brief  Opens (or creates) nook_dir and acquires a shared advisory lock to mark
 *      the stage directory as actively in use.
 */
[[nodiscard]] bool open_queue(directory& nook_dir, const logging_handler::ptr& p_logger) noexcept
{
    assert(! nook_dir.is_open());

    if (! nook_dir.open()) {
        GUT_LOG_WARN(p_logger, "Failed to open nook directory %s. Errno %d", nook_dir.path().data(), errno);
        return false;
    }
    if (! nook_dir.lock(false)) {
        GUT_LOG_WARN(p_logger, "Failed to lock nook directory %s. Errno %d", nook_dir.path().data(), errno);
        return false;
    }
    return true;
}

/**
 *  \brief  Atomically moves entry into the active directory of queue_head, forcing
 *      a directory rotation and retrying once on EEXIST filename collisions.
 */
[[nodiscard]] bool push_queue_item(entry& e, head& queue_head)
{
    assert(e.is_alive());
    tmp_dir::ptr p_dir = queue_head.get_active_dir(false);
    if (! p_dir) {
        return false;
    }
    if (e.move(p_dir)) {
        return true;
    }
    if (errno == EEXIST) {
        p_dir = queue_head.get_active_dir(true);
        return e.move(p_dir);
    }
    return false;
}

} // <anonymous> namespace

////////////////////////////////////////////////////////////////////////////////
// class sink_queue

sink_queue::sink_queue(const std::string_view& nook_dir, std::pmr::synchronized_pool_resource& dir_pool,
                       std::pmr::memory_resource* p_mem_res, const logging_handler::ptr& p_logger,
                       const std::function<bool()>& is_stop_fn)
    : m_nook_dir(nook_dir, p_mem_res)
    , m_p_logger(p_logger)
    , m_queue_head(m_nook_dir, dir_pool, m_p_logger, is_stop_fn)
{}

sink_queue::~sink_queue() noexcept
{
    if (m_nook_dir.is_open()) {
        m_nook_dir.unlock();
    }
}

bool sink_queue::create_item(entry& e, const std::string_view& name)
{
    return create_queue_item(e, name, m_queue_head);
}

bool sink_queue::open()
{
    return open_queue(m_nook_dir, m_p_logger);
}

/**
 *  \details    Uses ::renameat() to transfer the underlying file into the current
 *      active directory of m_queue_head and updates the entry's parent directory
 *      reference.
 */
bool sink_queue::push_item(entry& e)
{
    return push_queue_item(e, m_queue_head);
}

////////////////////////////////////////////////////////////////////////////////
// class queue

queue::queue(const std::string_view& nook_dir, cleaner& clnr, std::pmr::synchronized_pool_resource& dir_pool,
             std::pmr::memory_resource* p_mem_res, const logging_handler::ptr& p_logger,
             const std::function<bool()>& is_stop_fn)
    : m_is_stop_fn(is_stop_fn)
    , m_nook_dir(nook_dir, p_mem_res)
    , m_p_logger(p_logger)
    , m_cleaner(clnr)
    , m_queue_head(m_nook_dir, dir_pool, m_p_logger, m_is_stop_fn)
    , m_queue_tail(m_nook_dir, m_cleaner, dir_pool, p_mem_res, m_p_logger, m_is_stop_fn)
{}

queue::~queue() noexcept
{
    if (m_nook_dir.is_open()) {
        m_nook_dir.unlock();
    }
}

bool queue::create_item(entry& e, const std::string_view& name)
{
    return create_queue_item(e, name, m_queue_head);
}

bool queue::open()
{
    assert(! m_nook_dir.is_open());

    if (! open_queue(m_nook_dir, m_p_logger)) {
        return false;
    }
    if (! m_queue_tail.start()) {
        return false;
    }
    return true;
}

/**
 *  \details    Retrieves the next chronological file via m_queue_tail, acquires an
 *      exclusive lock, and transfers it into target using ::renameat(). Periodically
 *      triggers incremental cleaner steps.
 *
 *      Claims and transfers the oldest available item into target queue:
 *      1. Queries get queue tail for the next chronological filename.
 *      2. Opens and exclusively locks the file. Because a committing writer executes
 *         ::renameat() (triggering IN_MOVED_TO) slightly before releasing its LOCK_EX
 *         and closing its descriptor, entry opens may momentarily fail with
 *         EWOULDBLOCK/EAGAIN. A two-phase backoff (20 scheduler yields followed
 *         by 1 ms sleeps up to 200 attempts) bridges this commit window without
 *         losing the entry from the tail cache.
 *      3. Atomically moves the locked file into target queue.
 *      4. When the queue is drained, triggers at most one incremental cleaner step
 *         per second across all consumer threads via atomic CAS on cleaner time stamp.
 */
template<typename TTargetQueue>
bool queue::pop_item(entry& e, TTargetQueue& target, const size_t wait_ms)
{
    assert(! e.is_alive());

    std::string filename;
    tmp_dir::ptr p_file_dir;

    while (! m_is_stop_fn()) {
        if (m_queue_tail.get(filename, p_file_dir, wait_ms)) {
            // A writer atomically moves the file via renameat() before closing its descriptor
            // and releasing LOCK_EX. If we react to IN_MOVED_TO within that brief window,
            // e.open() fails with EWOULDBLOCK/EAGAIN. Use a two-phase backoff (short yields
            // for normal execution, 1 ms sleeps if the writer was preempted by the OS scheduler)
            // instead of dropping the filename from the tail cache.
            constexpr size_t k_max_open_attempts = 200;
            constexpr size_t k_yield_attempts = 20;
            for (size_t attempt = 0; attempt < k_max_open_attempts && ! m_is_stop_fn(); ++attempt) {
                if (e.open(p_file_dir, filename)) {
                    break;
                }
                if (errno != EWOULDBLOCK && errno != EAGAIN) {
                    break;
                }
                if (attempt < k_yield_attempts) {
                    std::this_thread::yield();
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }

            if (! e.is_open()) {
                continue;
            }

            if (target.push_item(e)) {
                return true;
            } else {
                e.close();
                return false;
            }
        }
        const size_t cur_time = monotime();
        if (m_cleaner_ts < cur_time) {
            m_cleaner.step(5, 120);
            m_cleaner_ts = cur_time;
        }
        //size_t expected_ts = m_cleaner_ts.load(std::memory_order_relaxed);
        //if (expected_ts < cur_time && m_cleaner_ts.compare_exchange_strong(expected_ts, cur_time, std::memory_order_acq_rel)) {
        //    m_cleaner.step(5, 120);
        //}
        return false;
    }

    return false;
}

bool queue::push_item(entry& e)
{
    return push_queue_item(e, m_queue_head);
}

template bool queue::pop_item<sink_queue>(entry&, sink_queue&, size_t);
template bool queue::pop_item<queue>(entry&, queue&, size_t);

} // namespace fq
} // namespace details
} // namespace gut
} // namespace wstux
