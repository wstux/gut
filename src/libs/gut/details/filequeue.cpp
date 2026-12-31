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

#include <sys/stat.h>

#include <cassert>
#include <utility>

#include "gut/filequeue.h"
#include "gut/details/logging.h"
#include "gut/details/filequeue/cleaner.h"
#include "gut/details/filequeue/queue.h"

namespace wstux {
namespace gut {
namespace {

/**
 *  \brief  Recursively creates path and applies mode permissions via POSIX syscalls
 *      without dynamic memory allocations.
 */
bool create_queue_dir(std::string_view path, mode_t mode, const logging_handler::ptr& p_logger) noexcept
{
    if (path.empty() || path.size() >= PATH_MAX) {
        GUT_LOG_ERROR(p_logger, "Invalid stage queue directory path length");
        return false;
    }

    char buf[PATH_MAX];
    std::memcpy(buf, path.data(), path.size());
    buf[path.size()] = '\0';

    // Strip trailing slashes (except root "/")
    size_t len = path.size();
    while (len > 1 && buf[len - 1] == '/') {
        buf[--len] = '\0';
    }

    for (size_t i = 1; i < len; ++i) {
        if (buf[i] == '/') {
            buf[i] = '\0';
            if (::mkdir(buf, mode) != 0 && errno != EEXIST) {
                GUT_LOG_ERROR(p_logger, "Failed to create intermediate directory %s (errno=%d)", buf, errno);
                return false;
            }
            buf[i] = '/';
        }
    }

    if (::mkdir(buf, mode) != 0 && errno != EEXIST) {
        GUT_LOG_ERROR(p_logger, "Failed to create stage queue directory %s (errno=%d)", buf, errno);
        return false;
    }

    if (::chmod(buf, mode) != 0) {
        GUT_LOG_ERROR(p_logger, "Failed to set permissions for stage queue directory %s (errno=%d)", buf, errno);
        return false;
    }
    return true;
}

} // <anonymous> namespace

////////////////////////////////////////////////////////////////////////////////
// struct sink_filequeue::deleter

void sink_filequeue::deleter::operator()(sink_filequeue* p_queue) const noexcept
{
    if (p_queue) {
        assert(p_mem_res != nullptr);
        p_queue->~sink_filequeue();
        p_mem_res->deallocate(p_queue, sizeof(sink_filequeue), alignof(sink_filequeue));
    }
}
////////////////////////////////////////////////////////////////////////////////
// class sink_filequeue::private_data

struct sink_filequeue::private_data final
{
    private_data(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                 const logging_handler::ptr& p_logger, std::pmr::memory_resource* p_mem_res)
        : dir_pool(std::pmr::pool_options{/*max_blocks_per_chunk=*/256, /*largest_required_pool_block=*/sizeof(details::tmp_dir)}, p_mem_res)
        , queue(path, dir_pool, p_mem_res, p_logger, is_stop_fn)
    {}

    std::pmr::synchronized_pool_resource dir_pool;
    details::fq::sink_queue queue;
};

////////////////////////////////////////////////////////////////////////////////
// class sink_filequeue

sink_filequeue::sink_filequeue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                               logging_handler::ptr&& p_logger, std::pmr::memory_resource* p_mem_res)
    : m_path(path)
    , m_is_stop_fn(is_stop_fn)
    , m_p_logger(std::move(p_logger))
{
    static_assert(sizeof(private_data) == k_queue_size, "Size mismatch");
    static_assert(alignof(private_data) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_private_data) private_data(path, m_is_stop_fn, m_p_logger, p_mem_res);
}

sink_filequeue::~sink_filequeue() noexcept
{
    impl().~private_data();
}

template<typename... TArgs>
sink_filequeue::ptr sink_filequeue::allocate_queue(std::pmr::memory_resource* p_mem_res, TArgs&&... args)
{
    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }

    void* p_raw = p_mem_res->allocate(sizeof(sink_filequeue), alignof(sink_filequeue));
    try {
        return ptr(::new (p_raw) sink_filequeue(std::forward<TArgs>(args)...), deleter{p_mem_res});
    } catch (...) {
        p_mem_res->deallocate(p_raw, sizeof(sink_filequeue), alignof(sink_filequeue));
        throw;
    }
}

sink_filequeue::item::ptr sink_filequeue::create()
{
    item::ptr p_item(item(std::as_const(m_p_logger)));

    if (! impl().queue.create_item(p_item->entry())) {
        assert(! p_item->entry().is_alive());
        p_item.reset();
    } else {
        assert(p_item->entry().is_alive());
    }
    return p_item;
}

sink_filequeue::ptr sink_filequeue::create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                                 logging_handler::ptr p_logger, std::pmr::memory_resource* p_mem_res)
{
    if (p_logger && (! p_logger->can_log_fn || ! p_logger->log_fn)) {
        p_logger.reset();
    }

    if (path.empty()) {
        GUT_LOG_ERROR(p_logger, "Sink filequeue directory path is empty");
        return nullptr;
    }

    constexpr mode_t k_dir_perms = S_IRWXU | S_IRWXG | S_IROTH; // 0774 (owner_all | group_all | others_read)
    if (! create_queue_dir(path, k_dir_perms, p_logger)) {
        return nullptr;
    }

    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }
    sink_filequeue::ptr p_queue = allocate_queue(p_mem_res, path, is_stop_fn, std::move(p_logger), p_mem_res);
    if (! p_queue->open()) {
        GUT_LOG_ERROR(p_queue->m_p_logger, "Failed to open sink filequeue directory %s", p_queue->m_path.c_str());
        return nullptr;
    }
    GUT_LOG_DEBUG(p_queue->m_p_logger, "Inited sink filequeue in directory %s", p_queue->m_path.c_str());
    return p_queue;
}

bool sink_filequeue::open()
{
    if (! impl().queue.open()) {
        GUT_LOG_ERROR(m_p_logger, "Failed to open queue directory");
        return false;
    }
    return true;
}

bool sink_filequeue::push(item::ptr& p_item)
{
    assert(p_item);
    if (! p_item) {
        return false;
    }

    const bool rc = impl().queue.push_item(p_item->entry());
    if (rc) {
        assert(p_item->entry().is_alive());
    }
    return rc;
}

sink_filequeue::private_data& sink_filequeue::impl() noexcept
{
    return *std::launder(reinterpret_cast<sink_filequeue::private_data*>(m_private_data));
}

const sink_filequeue::private_data& sink_filequeue::impl() const noexcept
{
    return *std::launder(reinterpret_cast<const sink_filequeue::private_data*>(m_private_data));
}

////////////////////////////////////////////////////////////////////////////////
// struct filequeue::deleter

void filequeue::deleter::operator()(filequeue* p_queue) const noexcept
{
    if (p_queue) {
        assert(p_mem_res != nullptr);
        p_queue->~filequeue();
        p_mem_res->deallocate(p_queue, sizeof(filequeue), alignof(filequeue));
    }
}

////////////////////////////////////////////////////////////////////////////////
// class filequeue::private_data

struct filequeue::private_data final
{
    private_data(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                 const logging_handler::ptr& p_logger, std::pmr::memory_resource* p_mem_res)
        : dir_pool(std::pmr::pool_options{/*max_blocks_per_chunk=*/256, /*largest_required_pool_block=*/sizeof(details::tmp_dir)}, p_mem_res)
        , cleaner(dir_pool, p_mem_res, is_stop_fn)
        , queue(path, cleaner, dir_pool, p_mem_res, p_logger, is_stop_fn)
    {}

    std::pmr::synchronized_pool_resource dir_pool;

    details::fq::cleaner cleaner;
    details::fq::queue queue;
};

////////////////////////////////////////////////////////////////////////////////
// class filequeue

filequeue::filequeue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                     logging_handler::ptr&& p_logger, std::pmr::memory_resource* p_mem_res)
    : m_path(path)
    , m_is_stop_fn(is_stop_fn)
    , m_p_logger(std::move(p_logger))
{
    static_assert(sizeof(private_data) == k_queue_size, "Size mismatch");
    static_assert(alignof(private_data) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_private_data) private_data(path, m_is_stop_fn, m_p_logger, p_mem_res);
}

filequeue::~filequeue() noexcept
{
    impl().~private_data();
}

template<typename... TArgs>
filequeue::ptr filequeue::allocate_queue(std::pmr::memory_resource* p_mem_res, TArgs&&... args)
{
    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }

    void* p_raw = p_mem_res->allocate(sizeof(filequeue), alignof(filequeue));
    try {
        return ptr(::new (p_raw) filequeue(std::forward<TArgs>(args)...), deleter{p_mem_res});
    } catch (...) {
        p_mem_res->deallocate(p_raw, sizeof(filequeue), alignof(filequeue));
        throw;
    }
}

bool filequeue::cleanup_garbage(int secs_offset, const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                bool remove_files, std::pmr::memory_resource* p_mem_res)
{
    if (path.empty()) {
        return false;
    }
    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }
    return details::fq::cleaner::cleanup(path, 0, secs_offset, remove_files, p_mem_res, is_stop_fn);
}

filequeue::item::ptr filequeue::create()
{
    item::ptr p_item(item(std::as_const(m_p_logger)));

    if (! impl().queue.create_item(p_item->entry())) {
        assert(! p_item->entry().is_alive());
        p_item.reset();
    } else {
        assert(p_item->entry().is_alive());
    }
    return p_item;
}

filequeue::ptr filequeue::create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                       logging_handler::ptr p_logger, std::pmr::memory_resource* p_mem_res)
{
    if (p_logger && (! p_logger->can_log_fn || ! p_logger->log_fn)) {
        p_logger.reset();
    }

    if (path.empty()) {
        GUT_LOG_ERROR(p_logger, "Filequeue directory path is empty");
        return nullptr;
    }

    constexpr mode_t k_dir_perms = S_IRWXU | S_IRWXG | S_IROTH; // 0774 (owner_all | group_all | others_read)
    if (! create_queue_dir(path, k_dir_perms, p_logger)) {
        return nullptr;
    }

    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }
    filequeue::ptr p_queue = allocate_queue(p_mem_res, path, is_stop_fn, std::move(p_logger), p_mem_res);
    if (! p_queue->open()) {
        GUT_LOG_ERROR(p_queue->m_p_logger, "Failed to open filequeue directory %s", p_queue->m_path.c_str());
        return nullptr;
    }
    GUT_LOG_DEBUG(p_queue->m_p_logger, "Inited filequeue in directory %s", p_queue->m_path.c_str());
    return p_queue;
}

filequeue::private_data& filequeue::impl() noexcept
{
    return *std::launder(reinterpret_cast<private_data*>(m_private_data));
}

const filequeue::private_data& filequeue::impl() const noexcept
{
    return *std::launder(reinterpret_cast<const private_data*>(m_private_data));
}

bool filequeue::open()
{
    if (! impl().queue.open()) {
        GUT_LOG_ERROR(m_p_logger, "Failed to open queue directory");
        return false;
    }
    return true;
}

filequeue::item::ptr filequeue::pop(filequeue& queue, size_t wait_ms)
{
    item::ptr p_item(item(std::as_const(m_p_logger)));

    if (! impl().queue.pop_item(p_item->entry(), queue.impl().queue, wait_ms)) {
        assert(! p_item->entry().is_alive());
        p_item.reset();
    } else {
        assert(p_item->entry().is_alive());
    }
    return p_item;
}

filequeue::item::ptr filequeue::pop(sink_filequeue& queue, size_t wait_ms)
{
    item::ptr p_item(item(std::as_const(m_p_logger)));

    if (! impl().queue.pop_item(p_item->entry(), queue.impl().queue, wait_ms)) {
        assert(! p_item->entry().is_alive());
        p_item.reset();
    } else {
        assert(p_item->entry().is_alive());
    }
    return p_item;
}

bool filequeue::push(item::ptr& p_item)
{
    assert(p_item);

    const bool rc = impl().queue.push_item(p_item->entry());
    if (rc) {
        assert(p_item->entry().is_alive());
    }
    return rc;
}

} // namespace gut
} // namespace wstux
