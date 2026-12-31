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

#ifndef _LIBS_GUT_DETAILS_ENTRY_H_
#define _LIBS_GUT_DETAILS_ENTRY_H_

#include <sys/types.h>

#include <memory>
#include <string_view>

#include "gut/logging_handler.h"
#include "gut/details/constants.h"
#include "gut/details/utils/tmp_dir.h"

namespace wstux {
namespace gut {
namespace details {

/**
 *  \brief  Low-level RAII handle representing a single locked file entry inside a
 *      queue directory.
 *
 *  \details    Encapsulates an open POSIX file descriptor protected by an exclusive
 *      advisory lock (LOCK_EX | LOCK_NB), its fixed-length filename, a reference to
 *      its parent directory and an optional read-only memory mapping.
 *
 *      State lifecycle:
 *      \code
 *      [ closed ] ──create() / open()──► [ open + LOCK_EX ] ──move()──► [ moved (still open) ]
 *          ▲                                     │                              │
 *          └─────────── close() / remove() ◄─────┴──────────────────────────────┘
 *      \endcode
 *
 *  \warning    Not thread-safe. A single entry instance must only be accessed by
 *      one thread at a time.
 */
class entry final
{
public:
    /// \brief  Constructs an empty, closed entry bound to logger.
    explicit entry(const logging_handler::ptr& p_logger)  noexcept;

    /// \brief  Unmaps any active region, closes the file descriptor, and releases the parent directory.
    ~entry() noexcept;

    /// \brief  Move constructor; transfers descriptor, mapping, and parent ownership from other.
    entry(entry&& other) noexcept;

    entry(const entry&) = delete;
    entry& operator=(const entry&) = delete;
    entry& operator=(entry&&) = delete;

    /// \brief  Unmaps any mapped region, closes the file descriptor, and resets the entry to closed state.
    void close() noexcept;

    /// \brief  Creates a new exclusively locked file inside directory.
    /// \param  p_dir - target directory handle (must be open).
    /// \param  name - explicit filename, or empty to auto-generate a *.dat name.
    /// \return true if the file was created, opened, and locked; false on error.
    bool create(const tmp_dir::ptr& p_dir, const std::string_view& name) noexcept;

    /// \brief  Checks whether the file descriptor is open and still has at least one hard link.
    [[nodiscard]] bool is_alive() const noexcept;

    /// \brief  Checks whether the entry currently holds an open file descriptor.
    [[nodiscard]] bool is_open() const noexcept;

    /// \brief  Checks whether a mmap region is currently active.
    [[nodiscard]] bool is_mapped() const noexcept { return m_map_addr != nullptr; }

    /// \brief  Maps a byte range into read-only virtual memory.
    /// \param  offset - byte offset within the file.
    /// \param  size - number of bytes to map (must be greater than 0).
    /// \return Pointer to the mapped memory region, or nullptr on failure.
    [[nodiscard]] const void* map(const off64_t offset, const size_t size) noexcept;

    /// \brief  Atomically moves the file into  new directory.
    /// \param  p_new_parent_dir - destination directory handle (must differ from the current parent).
    /// \return true if moved successfully; false on error (e.g., EEXIST).
    bool move(const tmp_dir::ptr& p_new_parent_dir) noexcept;

    /// \brief  Returns the filename of this entry.
    [[nodiscard]] std::string_view name() const noexcept { return std::string_view(m_name, gk_filename_length); }

    /// \brief  Opens an existing file and acquires an exclusive lock.
    /// \param  p_parent_dir - directory containing the file.
    /// \param  name - null-terminated filename.
    /// \return true if opened and exclusively locked; false if locked by another worker or on error.
    bool open(const tmp_dir::ptr& p_parent_dir, const std::string_view& name) noexcept;

    /// \brief  Reads up to size bytes starting at offset into buffer.
    /// \param  offset - non-negative byte offset in the file.
    /// \param  p_buffer - destination buffer (must not be nullptr).
    /// \param  size - maximum number of bytes to read.
    /// \return Number of bytes read (0 on EOF), or -1 on error.
    [[nodiscard]] ssize_t read(const off64_t offset, char* __restrict__ p_buffer, size_t size) noexcept;

    /// \brief  Unlinks the file from its parent directory and closes the entry.
    /// \return true if unlinked and closed; false on error.
    bool remove() noexcept;

    /// \brief  Returns the current file size in bytes.
    /// \return The current file size in bytes or -1 on error.
    [[nodiscard]] ssize_t size() const noexcept;

    /// \brief  Resizes the file to size bytes, invalidating any active mapping.
    /// \return true on success; false on error.
    bool truncate(const size_t size) noexcept;

    /// \brief  Releases any active mapping.
    void unmap() noexcept;

    /// \brief  Writes size bytes from buffer into the file at offset.
    /// \param  offset - non-negative byte offset for positional write, or less then 0 for current offset.
    /// \param  p_data - source buffer (must not be nullptr).
    /// \param  size - number of bytes to write.
    /// \return Total number of bytes written, or -1 on error.
    [[nodiscard]] ssize_t write(const off64_t offset, const char* __restrict__ p_data, const ssize_t size) noexcept;

private:
    const logging_handler::ptr& m_p_logger;
    char m_name[gk_filename_buffer_size];
    int m_fd = -1;
    tmp_dir::ptr m_p_parent_dir;

    const void* m_map_addr = nullptr;
    size_t m_map_size = 0;
    off64_t m_map_offset = 0;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_ENTRY_H_ */
