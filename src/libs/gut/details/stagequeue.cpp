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

#include "gut/stagequeue.h"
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

/**
 *  \brief  Joins root_path and queue_name into a 'std::pmr::string' allocated
 *      from memory resource.
 */
[[nodiscard]] std::pmr::string make_queue_path(std::string_view root_path, std::string_view queue_name, std::pmr::memory_resource* p_mem_res)
{
    assert(! root_path.empty());
    assert(! queue_name.empty());
    assert(p_mem_res != nullptr);

    std::pmr::string result(p_mem_res);
    result.reserve(root_path.size() + 1 + queue_name.size());
    result.append(root_path);

    if (result.back() != '/') {
        result.push_back('/');
    }

    result.append(queue_name);
    return result;
}

} // <anonymous> namespace

////////////////////////////////////////////////////////////////////////////////
// struct stagequeue::private_data

struct stagequeue::private_data final
{
    private_data(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                 const logging_handler::ptr& p_logger, std::pmr::memory_resource* p_mem_res)
        : dir_pool(std::pmr::pool_options{/*max_blocks_per_chunk=*/256, /*largest_required_pool_block=*/sizeof(details::tmp_dir)}, p_mem_res)
        , cleaner(dir_pool, p_mem_res, is_stop_fn)
        , input(make_queue_path(path, "input", p_mem_res), cleaner, dir_pool, p_mem_res, p_logger, is_stop_fn)
        , proc(make_queue_path(path, "proc", p_mem_res), dir_pool, p_mem_res, p_logger, is_stop_fn)
        , output(make_queue_path(path, "output", p_mem_res), dir_pool, p_mem_res, p_logger, is_stop_fn)
    {}

    private_data(const std::string_view& path, const std::string_view& out_path,
                 const std::function<bool()>& is_stop_fn, const logging_handler::ptr& p_logger,
                 std::pmr::memory_resource* p_mem_res)
        : dir_pool(std::pmr::pool_options{/*max_blocks_per_chunk=*/256, /*largest_required_pool_block=*/sizeof(details::tmp_dir)}, p_mem_res)
        , cleaner(dir_pool, p_mem_res, is_stop_fn)
        , input(make_queue_path(path, "input", p_mem_res), cleaner, dir_pool, p_mem_res, p_logger, is_stop_fn)
        , proc(make_queue_path(path, "proc", p_mem_res), dir_pool, p_mem_res, p_logger, is_stop_fn)
        , output(make_queue_path(out_path, "input", p_mem_res), dir_pool, p_mem_res, p_logger, is_stop_fn)
    {}

    std::pmr::synchronized_pool_resource dir_pool;

    details::fq::cleaner cleaner;

    details::fq::queue input;
    details::fq::sink_queue proc;
    details::fq::sink_queue output;
};

////////////////////////////////////////////////////////////////////////////////
// struct stagequeue::deleter

void stagequeue::deleter::operator()(stagequeue* p_queue) const noexcept
{
    if (p_queue) {
        assert(p_mem_res != nullptr);
        p_queue->~stagequeue();
        p_mem_res->deallocate(p_queue, sizeof(stagequeue), alignof(stagequeue));
    }
}

////////////////////////////////////////////////////////////////////////////////
// class stagequeue

stagequeue::stagequeue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                       logging_handler::ptr&& p_logger, std::pmr::memory_resource* p_mem_res)
    : m_path(path)
    , m_is_stop_fn(is_stop_fn)
    , m_p_logger(std::move(p_logger))
{
    static_assert(sizeof(private_data) == k_private_data_size, "Size mismatch");
    static_assert(alignof(private_data) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_private_data) private_data(path, m_is_stop_fn, m_p_logger, p_mem_res);
}

stagequeue::stagequeue(const std::string_view& path, const std::string_view& out_path,
                       const std::function<bool()>& is_stop_fn, logging_handler::ptr&& p_logger,
                       std::pmr::memory_resource* p_mem_res)
    : m_path(path)
    , m_is_stop_fn(is_stop_fn)
    , m_p_logger(std::move(p_logger))
{
    static_assert(sizeof(private_data) == k_private_data_size, "Size mismatch");
    static_assert(alignof(private_data) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_private_data) private_data(path, out_path, m_is_stop_fn, m_p_logger, p_mem_res);
}

stagequeue::~stagequeue() noexcept
{
    impl().~private_data();
}

template<typename... TArgs>
stagequeue::ptr stagequeue::allocate_queue(std::pmr::memory_resource* p_mem_res, TArgs&&... args)
{
    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }

    void* p_raw = p_mem_res->allocate(sizeof(stagequeue), alignof(stagequeue));
    try {
        return ptr(::new (p_raw) stagequeue(std::forward<TArgs>(args)...), deleter{p_mem_res});
    } catch (...) {
        p_mem_res->deallocate(p_raw, sizeof(stagequeue), alignof(stagequeue));
        throw;
    }
}

/**
 *  \details    Removes abandoned empty rotation directories across 'input', 'output' and
 *      purges unlocked stale files in 'proc', and deletes any malformed entries whose
 *      names do not conform to internal naming rules.
 */
bool stagequeue::cleanup_garbage(int secs_offset, const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                 const std::string_view& out_path, std::pmr::memory_resource* p_mem_res)
{
    if (path.empty() || ! is_stop_fn) {
        return false;
    }

    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }

    bool is_ok = true;
    is_ok &= details::fq::cleaner::cleanup(make_queue_path(path, "input", p_mem_res), 0, secs_offset, false, p_mem_res, is_stop_fn);
    is_ok &= details::fq::cleaner::cleanup(make_queue_path(path, "proc", p_mem_res), 0, secs_offset, true, p_mem_res, is_stop_fn);
    if (! out_path.empty()) {
        is_ok &= details::fq::cleaner::cleanup(make_queue_path(out_path, "input", p_mem_res), 0, secs_offset, false, p_mem_res, is_stop_fn);
    } else {
        is_ok &= details::fq::cleaner::cleanup(make_queue_path(path, "output", p_mem_res), 0, secs_offset, false, p_mem_res, is_stop_fn);
    }
    return is_ok;
}

/**
 *  \details    The newly created file is exclusively locked and invisible to consumers
 *      until item::commit() or item::rollback() is called. If an item instance is
 *      destroyed without an explicit call to the item::commit() or item::rollback(),
 *      it will remain in the 'proc' directory.
 */
stagequeue::item::ptr stagequeue::create()
{
    item::ptr p_item(item(impl().output, impl().input, std::as_const(m_p_logger)));

    if (! impl().proc.create_item(p_item->entry())) {
        assert(! p_item->entry().is_alive());
        p_item.reset();
    } else {
        assert(p_item->entry().is_alive());
    }
    return p_item;
}

/**
 *  \details    Creates a directory structure ('input', 'proc' and 'output' subdirectories)
 *      at the specified path, configures access permissions, and opens them.
 */
stagequeue::ptr stagequeue::create_queue(const std::string_view& path, const std::function<bool()>& is_stop_fn,
                                         logging_handler::ptr p_logger, std::pmr::memory_resource* p_mem_res)
{
    if (p_logger && (! p_logger->can_log_fn || ! p_logger->log_fn)) {
        p_logger.reset();
    }

    if (path.empty()) {
        GUT_LOG_ERROR(p_logger, "Stage queue directory path is empty");
        return nullptr;
    }

    constexpr mode_t k_dir_perms = S_IRWXU | S_IRWXG | S_IROTH; // 0774 (owner_all | group_all | others_read)
    if (! create_queue_dir(path, k_dir_perms, p_logger)) {
        return nullptr;
    }
    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }
    ptr p_queue = allocate_queue(p_mem_res, path, is_stop_fn, std::move(p_logger), p_mem_res);
    if (! p_queue->open()) {
        GUT_LOG_ERROR(p_queue->m_p_logger, "Failed to open stage queue directory %s", p_queue->m_path.c_str());
        return nullptr;
    }
    GUT_LOG_DEBUG(p_queue->m_p_logger, "Inited stage queue in directory %s", p_queue->m_path.c_str());
    return p_queue;
}

/**
 *  \details    Creates a directory structure ('input', 'proc' and 'output' subdirectories)
 *      at the specified path, configures access permissions, and opens them.
 *
 *      Instead of a local output directory, it uses the input directory of a queue located
 *      at the provided path. Calling item::commit() on items in this queue will deliver
 *      them directly into the input pool of the target queue.
 */
stagequeue::ptr stagequeue::create_queue(const std::string_view& path, const std::string_view& out_path,
                                         const std::function<bool()>& is_stop_fn, logging_handler::ptr p_logger,
                                         std::pmr::memory_resource* p_mem_res)
{
    if (p_logger && (! p_logger->can_log_fn || ! p_logger->log_fn)) {
        p_logger.reset();
    }

    if (path.empty() || out_path.empty()) {
        GUT_LOG_ERROR(p_logger, "Stage queue directory path or output directory path is empty");
        return nullptr;
    }

    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }

    constexpr mode_t k_dir_perms = S_IRWXU | S_IRWXG | S_IROTH; // 0774 (owner_all | group_all | others_read)
    if (! create_queue_dir(path, k_dir_perms, p_logger)) {
        return nullptr;
    }

    // Create output dirs
    const std::pmr::string out_input_path = make_queue_path(out_path, "input", p_mem_res);
    if (! create_queue_dir(out_input_path, k_dir_perms, p_logger)) {
        return nullptr;
    }

    constexpr mode_t k_out_root_perms = S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH; // 0754
    const std::pmr::string out_root_str(out_path, p_mem_res);
    if (::chmod(out_root_str.c_str(), k_out_root_perms) != 0) {
        GUT_LOG_ERROR(p_logger, "Failed to set permissions for stage queue output directory %s (errno=%d)",
                      out_root_str.c_str(), errno);
        return nullptr;
    }

    ptr p_queue = allocate_queue(p_mem_res, path, out_path, is_stop_fn, std::move(p_logger), p_mem_res);
    if (! p_queue->open()) {
        GUT_LOG_ERROR(p_queue->m_p_logger, "Failed to open stage queue directory %s", p_queue->m_path.c_str());
        return nullptr;
    }
    GUT_LOG_DEBUG(p_queue->m_p_logger, "Inited stage queue in directory %s", p_queue->m_path.c_str());
    return p_queue;
}

stagequeue::private_data& stagequeue::impl() noexcept
{
    return *std::launder(reinterpret_cast<private_data*>(m_private_data));
}

const stagequeue::private_data& stagequeue::impl() const noexcept
{
    return *std::launder(reinterpret_cast<const private_data*>(m_private_data));
}

bool stagequeue::open()
{
    if (! impl().input.open()) {
        GUT_LOG_ERROR(m_p_logger, "Failed to open input directory");
        return false;
    }
    if (! impl().proc.open()) {
        GUT_LOG_ERROR(m_p_logger, "Failed to open processing directory");
        return false;
    }
    if (! impl().output.open()) {
        GUT_LOG_ERROR(m_p_logger, "Failed to open output directory");
        return false;
    }
    return true;
}

/**
 *  \details    Atomically moves a file from input directory to the working directory
 *      and acquires an exclusive lock on the file. If the incoming queue is empty, the
 *      current thread blocks until a new file appears or a timeout expires.
 *
 * \warning     The caller **must** explicitly call item::commit() or item::rollback()
 *      when done. If an item instance is destroyed without an explicit call to the
 *      item::commit() or item::rollback(), it will remain in the 'proc' directory.
 */
stagequeue::item::ptr stagequeue::pop(size_t wait_ms)
{
    item::ptr p_item(item(impl().output, impl().input, std::as_const(m_p_logger)));

    if (! impl().input.pop_item(p_item->entry(), impl().proc, wait_ms)) {
        assert(! p_item->entry().is_alive());
        p_item.reset();
    } else {
        assert(p_item->entry().is_alive());
    }
    return p_item;
}

/**
 *  \details    Scans the proc directory for unlocked items left over after a crash or
 *      improper shutdown. Each found item is passed to rollback_fn. If the predicate
 *      returns true, the item is moved back to the input directory. Otherwise, it is
 *      moved to the dead directory (created on demand) for further inspection and
 *      analysis.
 */
bool stagequeue::rollback(const std::string_view& path, const std::function<bool(item::ptr&)>& rollback_fn,
                          const logging_handler::ptr& p_logger, const std::function<bool()>& is_stop_fn,
                          std::pmr::memory_resource* p_mem_res)
{
    if (path.empty() || ! rollback_fn || ! is_stop_fn) {
        GUT_LOG_ERROR(p_logger, "Stage queue rollback parameters are invalid");
        return false;
    }

    if (! p_mem_res) {
        p_mem_res = std::pmr::get_default_resource();
    }
    std::pmr::synchronized_pool_resource dir_pool{
        std::pmr::pool_options{/*max_blocks_per_chunk=*/256, /*largest_required_pool_block=*/sizeof(details::tmp_dir)}, p_mem_res
    };

    details::fq::cleaner cleaner(dir_pool, p_mem_res, is_stop_fn);

    details::fq::queue input(make_queue_path(path, "input", p_mem_res), cleaner, dir_pool, p_mem_res, p_logger, is_stop_fn);
    details::fq::sink_queue dead(make_queue_path(path, "dead", p_mem_res), dir_pool, p_mem_res, p_logger, is_stop_fn);
    details::fq::queue proc(make_queue_path(path, "proc", p_mem_res), cleaner, dir_pool, p_mem_res, p_logger, is_stop_fn);

    if (! input.open() || ! proc.open() || ! dead.open()) {
        GUT_LOG_ERROR(p_logger, "Failed to open input, proc or dead directory");
        return false;
    }

    bool all_rolled_back = true;
    while (! is_stop_fn()) {
        item::ptr p_item(item(dead, input, p_logger));

        if (! proc.pop_item(p_item->entry(), proc, 0)) {
            break;
        }

        if (rollback_fn(p_item)) {
            if (! p_item->rollback()) {
                GUT_LOG_ERROR(p_logger, "Failed to move item %s to input directory", p_item->entry().name().data());
                all_rolled_back = false;
            }
        } else {
            if (! p_item->commit()) {
                GUT_LOG_ERROR(p_logger, "Failed to move item %s to dead directory", p_item->entry().name().data());
            }
            all_rolled_back = false;
        }
    }

    if (is_stop_fn()) {
        return false;
    }

    cleaner.cleanup(0, 0);
    return all_rolled_back;
}

} // namespace gut
} // namespace wstux
