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
    ~sink_filequeue();

    sink_filequeue(const sink_filequeue& other) = delete;
    sink_filequeue& operator=(const sink_filequeue& other) = delete;

    sink_filequeue(sink_filequeue&& other) noexcept = delete;
    sink_filequeue& operator=(sink_filequeue&& other) noexcept = delete;

    /// \brief  Creates a new, empty item in the queue's working directory (`proc`).
    /// \return a pointer to the created element, or nullptr in the event of a file
    ///     system error or if the stop flag is triggered.
    item::ptr create();

    /// \brief  Returns the root path of the current queue on the file system.
    /// \return Thre current queue root path.
    const std::string& path() const { return m_path; }

    /// \brief  Add an element to the queue.
    /// \param  p_item - an element that needs to be placed into the queue.
    /// \return true if the element was successfully pushed, otherwise false.
    bool push(item::ptr& p_item);

    /// \brief  Creating a queue.
    /// \param  path - the path to the queue's root directory.
    /// \param  is_stop_fn - a functor for interrupting blocking operations when an application shuts down.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return A pointer to an initialized queue, or nullptr in case of an error.
    /// \details    Creates a directory structure at the specified path, configures
    ///     access permissions, and opens them.
    static ptr create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                            logging_handler::ptr p_logger = logging_handler::ptr(),
                            std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

private:
    struct private_data;

#if defined(GUT_QUEUE_SINK_FILEQUEUE_SIZE)
    static constexpr std::size_t k_queue_size = GUT_QUEUE_SINK_FILEQUEUE_SIZE;
#else
    static constexpr std::size_t k_queue_size = 296;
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
    ~filequeue();

    filequeue(const filequeue& other) = delete;
    filequeue& operator=(const filequeue& other) = delete;

    filequeue(filequeue&& other) noexcept = delete;
    filequeue& operator=(filequeue&& other) noexcept = delete;

    /// \brief  Creates a new, empty item in the queue's working directory (`proc`).
    /// \return a pointer to the created element, or nullptr in the event of a file
    ///     system error or if the stop flag is triggered.
    item::ptr create();

    /// \brief  Returns the root path of the current queue on the file system.
    /// \return Thre current queue root path.
    const std::string& path() const { return m_path; }

    /// \brief  Retrieves the next available item from the incoming queue.
    /// \param  queue - target queue to which the element will be moved.
    /// \param  wait_ms - the maximum time to wait for a new element to appear, in
    ///     milliseconds. Pass `0` for a non-blocking check.
    /// \return A pointer to the retrieved element, or nullptr if the queue is empty
    ///     upon expiration of the timeout or if a stop signal is received.
    /// \details    Atomically moves a file from input directory to the working directory
    ///     and acquires an exclusive lock on the file. If the incoming queue is empty,
    ///     the current thread blocks until a new file appears or a timeout occurs.
    item::ptr pop(filequeue& queue, size_t wait_ms);

    /// \brief  Retrieves the next available item from the incoming queue.
    /// \param  queue - target queue to which the element will be moved.
    /// \param  wait_ms - the maximum time to wait for a new element to appear, in
    ///     milliseconds. Pass `0` for a non-blocking check.
    /// \return A pointer to the retrieved element, or nullptr if the queue is empty
    ///     upon expiration of the timeout or if a stop signal is received.
    /// \details    Atomically moves a file from input directory to the working directory
    ///     and acquires an exclusive lock on the file. If the incoming queue is empty,
    ///     the current thread blocks until a new file appears or a timeout occurs.
    item::ptr pop(sink_filequeue& queue, size_t wait_ms);

    /// \brief  Add an element to the queue.
    /// \param  p_item - an element that needs to be placed into the queue.
    /// \return true if the element was successfully pushed, otherwise false.
    bool push(item::ptr& p_item);

    static bool cleanup_garbage(int secs_offset, const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                bool remove_files, std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

    /// \brief  Creating a queue.
    /// \param  path - the path to the queue's root directory.
    /// \param  is_stop_fn - a functor for interrupting blocking operations when an application shuts down.
    /// \param  p_mem_res - upstream memory resource for internal pools.
    /// \return A pointer to an initialized queue, or nullptr in case of an error.
    /// \details    Creates a directory structure at the specified path, configures
    ///     access permissions, and opens them.
    static ptr create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                            logging_handler::ptr p_logger = logging_handler::ptr(),
                            std::pmr::memory_resource* p_mem_res = std::pmr::get_default_resource());

private:
    struct private_data;

#if defined(GUT_QUEUE_FILEQUEUE_SIZE)
    static constexpr std::size_t k_queue_size = GUT_QUEUE_FILEQUEUE_SIZE;
#else
    static constexpr std::size_t k_queue_size = 2656;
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
