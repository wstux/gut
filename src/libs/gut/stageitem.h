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

#ifndef _LIBS_GUT_STAGEITEM_H_
#define _LIBS_GUT_STAGEITEM_H_

#include <sys/types.h>

#include <cstddef>
#include <optional>
#include <string_view>

#include "gut/export.h"
#include "gut/logging_handler.h"

namespace wstux {
namespace gut {
namespace details {

class entry;

namespace fq { class queue; class sink_queue; } // namespace fq

} // namespace details

class stagequeue;

/**
 *  \brief  Transactional item of a staged file queue.
 *
 *  \details    An item encapsulates an open file descriptor locked exclusively inside
 *      the 'proc' stage. State transitions (commit, rollback) are performed atomically
 *      via POSIX 'renameat', ensuring consumers never observe partially written files.
 *
 *      If a stageitem is destroyed without an explicit call to 'commit', 'rollback',
 *      or 'remove', its file descriptor is closed and the file remains inside 'proc'
 *      for crash recovery via 'stagequeue::rollback' or 'stagequeue::cleanup_garbage'.
 *
 *  Example usage
 *  \code{.cpp}
 *  // Writing data to a new item
 *  if (stageitem::ptr p_item = input_queue->create()) {
 *      const std::string payload = "Hello, FileQueue!";
 *      if (p_item->write(0, payload.data(), static_cast<ssize_t>(payload.size())) == static_cast<ssize_t>(payload.size())) {
 *          p_item->commit();
 *      }
 *  }
 *
 *  // Reading data via memory mapping
 *  if (stageitem::ptr p_item = output_queue->pop(500)) {
 *      if (const void* ptr = p_item->map()) {
 *          // Process p_item->size() bytes at ptr...
 *          p_item->commit();
 *      }
 *  }
 *  \endcode
 *
 *  \warning    Individual item instances are **not thread-safe**. Do not share a
 *      single item across multiple threads without external synchronization.
 */
class GUT_API stageitem final
{
public:
    using ptr = std::optional<stageitem>;

public:
    /// \brief  Releases any active memory mapping and closes the underlying file descriptor.
    ~stageitem() noexcept;

    stageitem(const stageitem& other) = delete;
    stageitem(stageitem&& other) noexcept;

    stageitem& operator=(stageitem&& other) noexcept;
    stageitem& operator=(const stageitem& other) = delete;

    /// \brief  Atomically commits the item to the target output stage and closes handle.
    /// \return true if the element was successfully committed; false otherwise.
    [[nodiscard]] bool commit() noexcept;

    /// \brief  Checks whether the item holds an open, unlinked-free file descriptor.
    /// \return true if the item is alive and has not been committed, rolled back, or removed; false otherwise.
    [[nodiscard]] bool is_alive() const noexcept;

    /// \brief  Checks whether a read-only memory mapping created by map is currently active.
    /// \return true if a memory mapping created by map is active; false otherwise.
    [[nodiscard]] bool is_mapped() const noexcept;

    /// \brief  Maps the entire contents of the item's file into read-only virtual memory.
    /// \return Pointer to the mapped memory region on success, or nullptr if empty or 'mmap()' failed.
    [[nodiscard]] const void* map() noexcept;

    /// \brief  Maps a specific byte range into read-only virtual memory.
    /// \param  offset - non-negative starting byte offset within the file.
    /// \param  size - number of bytes to map (must be greater than 0 and within file bounds).
    /// \return Pointer to the mapped memory region on success, or nullptr on invalid range or error.
    [[nodiscard]] const void* map(const off64_t offset, const size_t size) noexcept;

    /// \brief  Reads up to size bytes from the item's file starting at offset.
    /// \param  offset - non-negative byte offset in the file from which to begin reading..
    /// \param  p_buffer - destination buffer to receive the data (must not be nullptr).
    /// \param  size - maximum number of bytes to read.
    /// \return Number of bytes actually read (0 on EOF), or '-1' on error.
    [[nodiscard]] ssize_t read(const off64_t offset, char* __restrict__ p_buffer, const size_t size) noexcept;

    /// \brief  Permanently unlinks the item's underlying file from disk and closes the handle.
    /// \return true if the file was successfully removed; false if still mapped or on error.
    [[nodiscard]] bool remove() noexcept;

    /// \brief  Atomically rolls back the item to the incoming stage so it can be re-consumed.
    /// \return true if the element was successfully rolled back; false otherwise.
    [[nodiscard]] bool rollback() noexcept;

    /// \brief  Returns the current size of the item's file in bytes.
    /// \return File size in bytes on success, or '-1' if the item is not alive or fstat failed.
    [[nodiscard]] ssize_t size() const noexcept;

    /// \brief  Resizes the item's file to exactly size bytes, unmapping any active region first.
    /// \param  size - desired file size in bytes.
    /// \return true if the file was successfully resized; false on error.
    [[nodiscard]] bool truncate(const size_t size) noexcept;

    /// \brief  Releases any active memory mapping created by 'map()' (no-op if not mapped).
    /// \pre    'is_alive()' must be true.
    /// \see    map(), is_mapped()
    void unmap() noexcept;

    /// \brief  Writes size bytes from buffer into the item's file starting at offset.
    /// \param  offset - non-negative byte offset in the file at which to begin writing.
    /// \param  p_data - the source data buffer (must not be nullptr).
    /// \param  size - number of bytes to write.
    /// \return Number of bytes actually written on success, or '-1' on error.
    [[nodiscard]] ssize_t write(const off64_t offset, const char* __restrict__ p_data, const ssize_t size) noexcept;

private:
    struct private_data;

#if defined(GUT_QUEUE_STAGEITEM_SIZE)
    static constexpr std::size_t k_private_data_size = GUT_QUEUE_STAGEITEM_SIZE;
#else
    static constexpr std::size_t k_private_data_size = 88;
#endif

private:
    friend class stagequeue;

    stageitem(details::fq::sink_queue& commit_queue, details::fq::queue& rollback_queue, const logging_handler::ptr& p_logger) noexcept;

    details::entry& entry() noexcept;

    const details::entry& entry() const noexcept;

    private_data& impl() noexcept;

    const private_data& impl() const noexcept;

private:
    alignas(std::max_align_t) std::byte m_private_data[k_private_data_size];
};

} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_STAGEITEM_H_ */
