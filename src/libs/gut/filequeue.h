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

#ifndef _LIBS_GUT_FILEQUEUE_H_
#define _LIBS_GUT_FILEQUEUE_H_

#include <functional>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>

#include "gut/export.h"
#include "gut/fileitem.h"
#include "gut/logging_handler.h"

namespace wstux {
namespace gut {

/**
 *  \brief  Write-only, thread-safe and inter-process persistent file queue.
 *
 *  \details    Provides a producer-only handle to a single queue directory on
 *      disk without maintaining a reading '::inotify' tail. Supports creating
 *      exclusively locked items (create) and atomically moving existing item
 *      instances into the queue (push).
 *
 *      Automatically rotates subdirectories (primary/active directories) once
 *      directory metadata reaches 64 KiB (~1500-2000 entries) to prevent filesystem
 *      lookup degradation.
 *
 *  \note   All public member functions of queue are **thread-safe** and **process-safe**.
 */
class GUT_API sink_filequeue final
{
private:
    struct GUT_API deleter final
    {
        std::pmr::memory_resource* p_mem_res = nullptr;
        void operator()(sink_filequeue* p_queue) const noexcept;
    };

public:
    using item = fileitem;
    using ptr = std::unique_ptr<sink_filequeue, deleter>;

public:
    /// \brief  Destroys the sink queue and releases its shared directory lock.
    ~sink_filequeue() noexcept;

    sink_filequeue(const sink_filequeue& other) = delete;
    sink_filequeue(sink_filequeue&& other) noexcept = delete;
    sink_filequeue& operator=(const sink_filequeue& other) = delete;
    sink_filequeue& operator=(sink_filequeue&& other) noexcept = delete;

    /// \brief  Creates a new, empty, exclusively locked item inside the queue's active directory.
    /// \return Handle to the created item, or nullopt on filesystem error or stop signal.
    [[nodiscard]] item::ptr create();

    /// \brief  Returns the root path of the current queue on the file system.
    /// \return Thre current queue root path.
    [[nodiscard]] const std::string& path() const noexcept { return m_path; }

    /// \brief  Atomically moves an existing item into this queue.
    /// \param  p_item - item handle to be transferred into the queue.
    /// \return true if the element was successfully pushed; false otherwise.
    bool push(item::ptr& p_item);

    /// \brief  Creates and opens a write-only sink file queue at path.
    /// \param  path - path to the queue's root directory.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  p_logger - optional logging handler pointer.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return Owning pointer to an initialized queue, or nullptr on error.
    [[nodiscard]] static ptr create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                          logging_handler::ptr p_logger = logging_handler::ptr(),
                                          std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

private:
    struct private_data;

#if defined(GUT_QUEUE_SINK_FILEQUEUE_SIZE)
    static constexpr std::size_t k_queue_size = GUT_QUEUE_SINK_FILEQUEUE_SIZE;
#else
    static constexpr std::size_t k_queue_size = 304;
#endif

private:
    friend filequeue;

    sink_filequeue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                   logging_handler::ptr&& p_logger, std::pmr::memory_resource* p_mem_res);

    private_data& impl() noexcept;

    const private_data& impl() const noexcept;

    bool open();

    template<typename... TArgs>
    static ptr allocate_queue(std::pmr::memory_resource* p_mem_res, TArgs&&... args);

private:
    const std::string m_path;
    const std::function<bool()> m_is_stop_fn;

    logging_handler::ptr m_p_logger;

    alignas(std::max_align_t) std::byte m_private_data[k_queue_size];
};

/**
 *  \brief  Thread-safe and inter-process read-write persistent file queue.
 *
 *  \details    Combines a rotating directory writer, a K-way merging consumer backed
 *      by Linux '::inotify', and incremental garbage collection. Unlike 'stagequeue'
 *      (which manages fixed 'input'/'proc'/'output' stages), 'filequeue' operates on
 *      a single directory tree and lets the caller specify the destination working
 *      queue on each 'pop' call.
 *
 *  Example usage:
 *  \code{.cpp}
 *  std::function<bool()> stop_fn = []() { return false; };
 *  wstux::gut::filequeue::ptr inbox = wstux::gut::filequeue::create_queue("/var/spool/app/inbox", stop_fn);
 *  wstux::gut::sink_filequeue::ptr wip = wstux::gut::sink_filequeue::create_queue("/var/spool/app/wip", stop_fn);
 *
 *  // Produce an item
 *  if (wstux::gut::fileqitem::ptr p_item = inbox->create()) {
 *      const std::string msg = "payload";
 *      if (p_item->write(0, msg.data(), static_cast<ssize_t>(msg.size())) == static_cast<ssize_t>(msg.size())) {
 *          inbox->push(p_item);
 *      }
 *  }
 *
 *  // Pop an item atomically into 'wip'
 *  if (wstux::gut::fileqitem::ptr p_item = inbox->pop(*wip, 500)) {
 *      // Process r_item...
 *      p_item->remove();
 *  }
 *  \endcode
 *
 *  \note   All public member functions of queue are **thread-safe** and **process-safe**.
 */
class GUT_API filequeue final
{
private:
    struct GUT_API deleter final
    {
        std::pmr::memory_resource* p_mem_res = nullptr;
        void operator()(filequeue* p_queue) const noexcept;
    };

public:
    using item = fileitem;
    using ptr = std::unique_ptr<filequeue, deleter>;

public:
    /// \brief  Destroys the queue, unregisters '::inotify' watches, and unlocks the directory.
    ~filequeue() noexcept;

    filequeue(const filequeue& other) = delete;
    filequeue(filequeue&& other) noexcept = delete;
    filequeue& operator=(const filequeue& other) = delete;
    filequeue& operator=(filequeue&& other) noexcept = delete;

    /// \brief  Creates a new, empty, exclusively locked item inside the queue's active directory.
    /// \return Handle to the created item, or nullopt on filesystem error or stop signal.
    [[nodiscard]] item::ptr create();

    /// \brief  Returns the root path of the current queue on the file system.
    /// \return Thre current queue root path.
    [[nodiscard]] const std::string& path() const noexcept { return m_path; }

    /// \brief  Retrieves the oldest available item and atomically moves it into queue.
    /// \param  queue - target queue to which the element will be moved during processing.
    /// \param  wait_ms - maximum time to wait for a new element to appear, in milliseconds ('0' for non-blocking poll).
    /// \return Handle to the retrieved item, or nullopt on timeout, stop signal, or error.
    [[nodiscard]] item::ptr pop(filequeue& queue, size_t wait_ms);

    /// \brief  Retrieves the oldest available item and atomically moves it into queue.
    /// \param  queue - target queue to which the element will be moved during processing.
    /// \param  wait_ms - maximum time to wait for a new element to appear, in milliseconds ('0' for non-blocking poll).
    /// \return Handle to the retrieved item, or nullopt on timeout, stop signal, or error.
    [[nodiscard]] item::ptr pop(sink_filequeue& queue, size_t wait_ms);

    /// \brief  Atomically moves an existing item into this queue.
    /// \param  p_item - valid, locked item handle to be transferred into the queue.
    /// \return true if the element was successfully pushed; false otherwise.
    bool push(item::ptr& p_item);

    /// \brief  Performs deep recursive garbage collection on a queue directory.
    /// \param  secs_offset - minimum age in seconds before an unlocked directory can be purged.
    /// \param  path - path to the queue's root directory.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  remove_files - 'true' to delete unlocked stale files, 'false' to remove only empty/malformed directories.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return true if all eligible garbage was removed; 'false' otherwise.
    static bool cleanup_garbage(int secs_offset, const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                bool remove_files, std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

    /// \brief  Creates and opens a read-write file queue at path.
    /// \param  path - path to the queue's root directory.
    /// \param  is_stop_fn - functor for interrupting operations when an application shuts down.
    /// \param  p_logger - optional logging handler pointer.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return Owning pointer to an initialized queue, or nullptr on error.
    [[nodiscard]] static ptr create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                          logging_handler::ptr p_logger = logging_handler::ptr(),
                                          std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

private:
    struct private_data;

#if defined(GUT_QUEUE_FILEQUEUE_SIZE)
    static constexpr std::size_t k_queue_size = GUT_QUEUE_FILEQUEUE_SIZE;
#else
    static constexpr std::size_t k_queue_size = 2664;
#endif

private:
    filequeue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
              logging_handler::ptr&& p_logger, std::pmr::memory_resource* p_mem_res);

    bool open();

    private_data& impl() noexcept;

    const private_data& impl() const noexcept;

    template<typename... TArgs>
    static ptr allocate_queue(std::pmr::memory_resource* p_mem_res, TArgs&&... args);

private:
    const std::string m_path;
    const std::function<bool()> m_is_stop_fn;

    logging_handler::ptr m_p_logger;

    alignas(std::max_align_t) std::byte m_private_data[k_queue_size];
};

} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_FILEQUEUE_H_ */
