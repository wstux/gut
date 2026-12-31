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

#include <cassert>

#include "gut/stageitem.h"
#include "gut/details/entry.h"
#include "gut/details/logging.h"
#include "gut/details/filequeue/queue.h"

namespace wstux {
namespace gut {

////////////////////////////////////////////////////////////////////////////////
// struct stageitem::private_data

struct stageitem::private_data final
{
    private_data(details::fq::sink_queue& commit_q, details::fq::queue& rollback_q, const logging_handler::ptr& logger)
        : p_logger(logger)
        , entry(logger)
        , commit_queue(commit_q)
        , rollback_queue(rollback_q)
    {}

    private_data(private_data&& other) noexcept
        : p_logger(other.p_logger)
        , entry(std::move(other.entry))
        , commit_queue(other.commit_queue)
        , rollback_queue(other.rollback_queue)
    {}

    const logging_handler::ptr& p_logger;
    details::entry entry;

    details::fq::sink_queue& commit_queue;
    details::fq::queue& rollback_queue;
};

////////////////////////////////////////////////////////////////////////////////
// class stageitem

stageitem::stageitem(details::fq::sink_queue& commit_queue, details::fq::queue& rollback_queue, const logging_handler::ptr& p_logger) noexcept
{
    static_assert(sizeof(private_data) == k_private_data_size, "Size mismatch");
    static_assert(alignof(private_data) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_private_data) private_data(commit_queue, rollback_queue, p_logger);
}

stageitem::stageitem(stageitem&& other) noexcept
{
    ::new (m_private_data) private_data(std::move(other.impl()));
}

stageitem::~stageitem() noexcept
{
    impl().~private_data();
}

stageitem& stageitem::operator=(stageitem&& other) noexcept
{
    if (this != &other) {
        impl().~private_data();
        ::new (m_private_data) private_data(std::move(other.impl()));
    }
    return *this;
}

/**
 *  \details    Atomically moves a file from the working directory to the target
 *      output directory and releases the resources being used. Following a
 *      successful call, the object becomes inactive.
 */
bool stageitem::commit() noexcept
{
    assert(entry().is_alive());

    if (! entry().is_alive()) {
        GUT_LOG_ERROR(impl().p_logger, "Item '%s' is not alive or already committed", entry().name().data());
        return false;
    }

    if (impl().commit_queue.push_item(entry())) {
        entry().close();
        return true;
    }

    return false;
}

details::entry& stageitem::entry() noexcept
{
    return impl().entry;
}

const details::entry& stageitem::entry() const noexcept
{
    return impl().entry;
}

stageitem::private_data& stageitem::impl() noexcept
{
    return *std::launder(reinterpret_cast<private_data*>(m_private_data));
}

const stageitem::private_data& stageitem::impl() const noexcept
{
    return *std::launder(reinterpret_cast<const private_data*>(m_private_data));
}

bool stageitem::is_alive() const noexcept
{
    return entry().is_alive();
}

bool stageitem::is_mapped() const noexcept
{
    assert(entry().is_alive());
    return entry().is_mapped();
}

/**
 *  \details    Convenience overload that maps size() bytes starting at offset 0.
 *      If a mapping already exists, it is replaced or reused depending on
 *      implementation.
 *
 *  \note   The returned pointer remains valid until unmap(), commit(), rollback(),
 *      remove(), or the destructor is called.
 */
const void* stageitem::map() noexcept
{
    assert(entry().is_alive());
    const off64_t file_size = size();
    if (file_size > 0) {
        return entry().map(0, static_cast<size_t>(file_size));
    }
    return nullptr;
}

/**
 *  \details    Validates that [offset, offset + size) lies within the current file
 *      bounds without signed integer overflow before delegating to 'entry::map'.
 */
const void* stageitem::map(const off64_t offset, const size_t size) noexcept
{
    assert(entry().is_alive());
    if ((offset < 0) || (size == 0)) {
        return nullptr;
    }
    const ssize_t file_size = stageitem::size();
    if ((file_size <= 0) || (offset > file_size)) {
        return nullptr;
    }
    if (static_cast<size_t>(file_size - offset) < size) {
        return nullptr;
    }
    return entry().map(offset, size);
}

ssize_t stageitem::read(const off64_t offset, char* __restrict__ p_buffer, const size_t size) noexcept
{
    assert(entry().is_alive());
    return entry().read(offset, p_buffer, size);
}

/**
 *  \details    Unlinks the file from 'proc', and closes the descriptor. After a
 *      successful call, is_alive() becomes 'false'.
 */
bool stageitem::remove() noexcept
{
    assert(entry().is_alive());
    if (is_mapped()) {
        return false;
    }
    return entry().remove();
}

/**
 *  \details    Returns a file from the working directory back to the incoming directory
 *      of the current queue, making it available for retrieval once again.
 */
bool stageitem::rollback() noexcept
{
    assert(entry().is_alive());

    if (! entry().is_alive()) {
        GUT_LOG_ERROR(impl().p_logger, "Item '%s' is not alive or already rolled back", entry().name().data());
        return false;
    }

    if (impl().rollback_queue.push_item(entry())) {
        entry().close();
        return true;
    }

    return false;
}

ssize_t stageitem::size() const noexcept
{
    assert(entry().is_alive());
    return entry().size();
}

/**
 *  \details    If the file was larger than size, extra data is discarded. If it was
 *      smaller, it is extended and zero-filled. Any active memory mapping is unmapped
 *      prior to resizing.
 */
bool stageitem::truncate(const size_t size) noexcept
{
    assert(entry().is_alive());
    return entry().truncate(size);
}

/**
 *  \details    Safe to call even if is_mapped() is false (no-op in that case).
 */
/**
 *  \details    Safe to call even if is_mapped() is false (no-op in that case).
 *      Requires the item to still be alive ('is_alive() == true').
 */
void stageitem::unmap() noexcept
{
    assert(entry().is_alive());
    entry().unmap();
}

ssize_t stageitem::write(const off64_t offset, const char* __restrict__ p_data, const ssize_t size) noexcept
{
    assert(entry().is_alive());
    return entry().write(offset, p_data, size);
}

} // namespace gut
} // namespace wstux
