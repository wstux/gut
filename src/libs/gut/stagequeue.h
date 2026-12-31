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

#ifndef _LIBS_GUT_STAGEQUEUE_H_
#define _LIBS_GUT_STAGEQUEUE_H_

#include <functional>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>

#include "gut/export.h"
#include "gut/logging_handler.h"
#include "gut/stageitem.h"

namespace wstux {
namespace gut {

/**
 *  \brief  Thread-safe and inter-process transactional file queue.
 *
 *  \details    The class provides a high-level interface for exchanging events via the
 *      file system. The queue ensures data integrity in the event of failures and
 *      supports concurrent operation by multiple writer processes and reader threads.
 *
 *      Within the root path, a queue manages three subdirectories:
 *      - input: incoming items awaiting processing. Tracked via inotify;
 *      - proc: a workspace where items are located while being created or processed;
 *      - output: outgoing items following a successful call to item::commit().
 *
 *      Operational logic and data lifecycle:
 *      1. Creating an item: the file is created within the internal 'proc' directory.
 *         It remains invisible to readers until 'item::commit()' is called.
 *      2. Popping an item: the reader identifies the chronologically oldest file within
 *         'input' (using a K-way merge algorithm across rotation subdirectories),
 *         atomically moves it to 'proc', and returns a pointer to the 'item'. If the
 *         queue is empty, the thread sleeps-waiting via 'poll()' - for a duration of
 *         'wait_ms'.
 *      3. Processing complete:
 *         - 'commit' moves an element from 'proc' to 'output' (or to the 'input' of
 *           the target queue);
 *         - 'rollback' returns an item from 'proc' back to the 'input' of the current queue.
 *
 *      To prevent filesystem degradation when accumulating hundreds of thousands of files,
 *      'stagequeue' automatically rotates subdirectories ('primary_dir / active_dir') once
 *      directory metadata reaches 32 KB (~1,500 entries). Readers merge active streams
 *      chronologically using a **K-way Merge** algorithm with a bounded sliding window
 *      of open directories.
 *
 *  Message Lifecycle
 *  \code{.text}
 *    [stagequeue::create()] ──► proc/ ──[item::commit()]──► output/
 *                                 │
 *                         [item::rollback()]
 *                                 ▼
 *                              input/ ──[stagequeue::pop()]──► proc/
 *  \endcode
 *
 *  Example usage
 *  \code{.cpp}
 *  const std::function<bool()> stop_fn = []() { return false; };
 *  wstux::gut::stagequeue::ptr rx =
 *      wstux::gut::stagequeue::create_queue("/var/spool/app/rx", stop_fn);
 *  wstux::gut::stagequeue::ptr tx =
 *      wstux::gut::stagequeue::create_queue("/var/spool/app/tx", rx->path(), stop_fn);
 *
 *  // Produce an item
 *  if (wstux::gut::stageitem::ptr p_item = tx->create()) {
 *      // Write payload to w_item...
 *      p_item->commit(); // Atomically moves item into rx/input
 *  }
 *
 *  // Consume an item (wait up to 500 ms)
 *  if (wstux::gut::stageitem::ptr p_item = rx->pop(500)) {
 *      if (process(*p_item)) {
 *          p_item->commit();
 *      } else {
 *          p_item->rollback(); // Returns item back to rx/input
 *      }
 *  }
 *  \endcode
 *
 *  \note   All public member functions of 'stagequeue' are **thread-safe** and **process-safe**.
 *
 *  \attention  The library implements a one-message-per-file architecture optimized
 *      for medium to large payloads (several kilobytes to tens of megabytes). It is
 *      not recommended for tiny payloads (< 1–4 KB) due to SSD page/block write
 *      amplification and inode exhaustion.
 */
class GUT_API stagequeue final
{
private:
    struct GUT_API deleter final
    {
        std::pmr::memory_resource* p_mem_res = nullptr;
        void operator()(stagequeue* p_queue) const noexcept;
    };

public:
    using item = stageitem;
    using ptr = std::unique_ptr<stagequeue, deleter>;

public:
    /// \brief  Destroys the queue, unregisters watches, and unlocks stage directories.
    ~stagequeue() noexcept;

    stagequeue(const stagequeue&) = delete;
    stagequeue(stagequeue&&) noexcept = delete;
    stagequeue& operator=(const stagequeue&) = delete;
    stagequeue& operator=(stagequeue&&) noexcept = delete;

    /// \brief  Creates a new, empty, exclusively locked item in the queue's working directory (`proc`).
    /// \return Handle to the created item, or nullopt on filesystem error or stop signal.
    [[nodiscard]] item::ptr create();

    /// \brief  Returns the root path of the current queue on the filesystem.
    /// \return The current queue root path.
    [[nodiscard]] const std::string& path() const noexcept { return m_path; }

    /// \brief  Retrieves the oldest available item from the input stage and moves it into proc.
    /// \param  wait_ms - maximum time to wait for a new element to appear, in milliseconds (0 for non-blocking poll).
    /// \return Handle to the retrieved item, or nullopt on timeout, stop signal, or error.
    [[nodiscard]] item::ptr pop(size_t wait_ms);

    /// \brief  Performs deep recursive garbage collection across the queue's directory hierarchy.
    /// \param  secs_offset - minimum age in seconds before an unlocked file in 'proc' can be purged.
    /// \param  path - path to the queue's root directory.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  out_path - optional path to a chained downstream queue (cleans 'out_path/input' instead of 'path/output').
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return true if all eligible garbage was removed; false otherwise.
    static bool cleanup_garbage(int secs_offset, const std::string_view& path,
                                const std::function<bool()>& is_stop_fn, const std::string_view& out_path = std::string_view(),
                                std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());


    /// \brief  Creates and opens a standalone queue with local 'input', 'proc', and 'output' stages.
    /// \param  path - path to the queue's root directory.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  p_logger - optional logging handler pointer.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return Owning pointer to an initialized queue, or nullptr on error.
    [[nodiscard]] static ptr create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                          logging_handler::ptr p_logger = logging_handler::ptr(),
                                          std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());


    /// \brief  Creates and opens a chained queue whose commit delivers items directly to 'out_path/input'.
    /// \param  path - path to the queue's root directory.
    /// \param  out_path - path to the root directory of the downstream recipient queue.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  p_logger - optional logging handler pointer.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return Owning pointer to an initialized queue, or nullptr on error.
    [[nodiscard]] static ptr create_queue(const std::string_view& path, const std::string_view& out_path,
                                          const std::function<bool()>& is_stop_fn, logging_handler::ptr p_logger = logging_handler::ptr(),
                                          std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());


    /// \brief  Recovers abandoned unlocked items from 'proc' back to 'input' (or quarantines them in 'dead').
    /// \param  path - root path of the queue.
    /// \param  rollback_fn - predicate invoked on each recovered item ('true' -> rollback to 'input', 'false' -> move to 'dead').
    /// \param  p_logger - optional logging handler pointer.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return true if all found elements were rolled back to 'input'; 'false' if any were quarantined or on error.
    static bool rollback(const std::string_view& path, const std::function<bool(item::ptr&)>& rollback_fn,
                         const logging_handler::ptr& p_logger, const std::function<bool()>& is_stop_fn,
                         std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

private:
    struct private_data;

#if defined(GUT_QUEUE_STAGEQUEUE_SIZE)
    static constexpr std::size_t k_private_data_size = GUT_QUEUE_STAGEQUEUE_SIZE;
#else
    static constexpr std::size_t k_private_data_size = 3000;
#endif

private:
    stagequeue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
               logging_handler::ptr&& p_logger, std::pmr::memory_resource* p_mem_res);

    stagequeue(const std::string_view& path, const std::string_view& out_path,
               const std::function<bool()>& is_stop_fn, logging_handler::ptr&& p_logger,
               std::pmr::memory_resource* p_mem_res);

    bool open();

    private_data& impl() noexcept;

    const private_data& impl() const noexcept;

    template<typename... TArgs>
    static ptr allocate_queue(std::pmr::memory_resource* p_mem_res, TArgs&&... args);

private:
    const std::string m_path;
    const std::function<bool()> m_is_stop_fn;

    logging_handler::ptr m_p_logger;

    alignas(std::max_align_t) std::byte m_private_data[k_private_data_size];
};

} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_STAGEQUEUE_H_ */
