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

#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <utility>

#include "gut/details/entry.h"
#include "gut/details/logging.h"
#include "gut/details/retry_eintr.h"
#include "gut/details/utils/generator.h"
#include "gut/details/utils/tmp_dir.h"

namespace wstux {
namespace gut {
namespace details {

entry::entry(const logging_handler::ptr& p_logger) noexcept
    : m_p_logger(p_logger)
{
    m_name[0] = '\0';
}

entry::entry(entry&& other) noexcept
    : m_p_logger(other.m_p_logger)
    , m_fd(std::exchange(other.m_fd, -1))
    , m_p_parent_dir(std::move(other.m_p_parent_dir))
    , m_map_addr(std::exchange(other.m_map_addr, nullptr))
    , m_map_size(std::exchange(other.m_map_size, 0))
    , m_map_offset(std::exchange(other.m_map_offset, 0))
{
    std::memcpy(m_name, other.m_name, sizeof(m_name));
    other.m_name[0] = '\0';
}

entry::~entry() noexcept
{
    close();
}

void entry::close() noexcept
{
    unmap();
    __GUT_CLOSE_FD(m_fd);
    m_name[0] = '\0';
    atomic_store(&m_p_parent_dir, tmp_dir::ptr());
}

/**
 *  \details    Creates a new file exclusively (O_CREAT | O_EXCL) relative to p_dir.
 *      When name is empty, generates a chronologically sortable Base64 name with a
 *      .dat suffix and retries up to 8 times on EEXIST collisions. Immediately
 *      acquires a non-blocking LOCK_EX before returning so concurrent cleaners or
 *      consumers cannot touch the uncommitted file.
 */
bool entry::create(const tmp_dir::ptr& p_dir, const std::string_view& name) noexcept
{
    if (__GUT_IS_OPEN_FD(m_fd)) {
        return false;
    }
    if (! p_dir || (! name.empty() && name.size() != gk_filename_length)) {
        return false;
    }
    for (size_t i = 0; i < 8 && ! __GUT_IS_OPEN_FD(m_fd); ++i) {
        if (! name.empty()) {
            std::memcpy(m_name, name.data(), gk_filename_length);
        } else {
            generate_name(m_name, gk_filename_buffer_size);
            std::memcpy(m_name + gk_name_length, ".dat", gk_filename_ext_length);
        }
        m_name[gk_filename_buffer_size - 1] = '\0';

        constexpr int flags = O_CREAT | O_EXCL | O_RDWR | O_NOCTTY | O_CLOEXEC | O_LARGEFILE | O_NOFOLLOW | O_NOATIME;
        constexpr int mode = S_IRUSR | S_IWUSR; // 0600
        m_fd = RETRY_EINTR(::openat(p_dir->fd(), m_name, flags, mode));
        if (! __GUT_IS_OPEN_FD(m_fd)) {
            if (errno != EEXIST) {
                m_name[0] = '\0';
                return false;
            }
        } else {
            atomic_store(&m_p_parent_dir, p_dir);
            if (! __GUT_LOCK_FD(m_fd, true)) {
                close();
                return false;
            }
            return true;
        }
    }

    m_name[0] = '\0';
    return false;
}

bool entry::is_alive() const noexcept
{
    if (! __GUT_IS_OPEN_FD(m_fd)) {
        return false;
    }
    struct ::stat64 info;
    const int rc = RETRY_EINTR(::fstat64(m_fd, &info));
    return (rc == 0) ? info.st_nlink > 0 : false;
}

bool entry::is_open() const noexcept
{
    return __GUT_IS_OPEN_FD(m_fd);
}

/**
 *  \details    Reuses an existing read-only mapping if both offset and size match
 *      the active mapping; otherwise unmaps the previous region and invokes mmap.
 */
const void* entry::map(const off64_t offset, const size_t size) noexcept
{
    assert(__GUT_IS_OPEN_FD(m_fd));
    assert(size > 0);
    if (m_map_addr && (m_map_offset == offset) && (m_map_size == size)) {
        return m_map_addr;
    }

    static const off64_t k_page_size = static_cast<off64_t>(::sysconf(_SC_PAGESIZE));
    const off64_t aligned_offset = (offset / k_page_size) * k_page_size;
    const std::size_t page_delta = static_cast<std::size_t>(offset - aligned_offset);
    const std::size_t aligned_size = size + page_delta;

    // If the active mapping already covers the requested range, reuse it without remapping
    if (m_map_addr && (m_map_offset == aligned_offset) && (m_map_size >= aligned_size)) {
        return static_cast<const char*>(m_map_addr) + page_delta;
    }

    unmap();

    m_map_addr = ::mmap64(nullptr, size, PROT_READ, MAP_SHARED | MAP_FILE, m_fd, offset);
    if (m_map_addr && (m_map_addr != MAP_FAILED)) {
        m_map_offset = offset;
        m_map_size = size;
    } else {
        m_map_addr = nullptr;
        GUT_LOG_WARN(m_p_logger, "Failed to mmap entry '%s'. Errno %d", m_name, errno);
    }

    return m_map_addr;
}

/**
 *  \details    Performs an atomic POSIX ::renameat() from the current parent directory
 *      to new directory while keeping the file descriptor and its LOCK_EX advisory
 *      lock intact. Updates parent directory atomically upon success.
 */
bool entry::move(const tmp_dir::ptr& p_new_parent_dir) noexcept
{
    assert(m_name[0] != '\0');

    tmp_dir::ptr p_cur_parent_dir = atomic_load(&m_p_parent_dir);
    assert(p_cur_parent_dir && p_new_parent_dir);

    if (m_name[0] == '\0') {
        return false;
    }

    if (! p_cur_parent_dir || ! p_new_parent_dir) {
        return false;
    }

    if (p_cur_parent_dir->fd() == p_new_parent_dir->fd()) {
        return false;
    }

    const int rc = RETRY_EINTR(::renameat(p_cur_parent_dir->fd(), m_name, p_new_parent_dir->fd(), m_name));
    if (rc == 0) {
        atomic_store(&m_p_parent_dir, p_new_parent_dir);
        return true;
    }
    GUT_LOG_WARN(m_p_logger, "Failed to move entry '%s'. Errno %d", m_name, errno);
    return false;
}

/**
 *  \details    Opens name relative to parent directory and immediately attempts to
 *      acquire a non-blocking exclusive lock (LOCK_EX | LOCK_NB). If another consumer
 *      or committing writer currently holds the lock, closes the descriptor.
 */
bool entry::open(const tmp_dir::ptr& p_parent_dir, const std::string_view& name) noexcept
{
    assert(m_name[0] == '\0');
    assert(p_parent_dir);

    if (__GUT_IS_OPEN_FD(m_fd) || m_name[0] != '\0') {
        return false;
    }
    if (! p_parent_dir || name.size() != gk_filename_length) {
        return false;
    }

    constexpr int flags = O_RDWR | O_NOATIME | O_NOCTTY | O_CLOEXEC | O_LARGEFILE | O_NOFOLLOW;
    constexpr int mode = S_IRUSR | S_IWUSR; // 0600
    m_fd = RETRY_EINTR(::openat(p_parent_dir->fd(), name.data(), flags, mode));
    if (! __GUT_IS_OPEN_FD(m_fd)) {
        GUT_LOG_WARN(m_p_logger, "Failed to open entry '%.*s'. Errno %d", static_cast<int>(name.size()), name.data(), errno);
        return false;
    }
    if (! __GUT_LOCK_FD(m_fd, true)) {
        GUT_LOG_WARN(m_p_logger, "Failed to lock entry '%.*s'. Errno %d", static_cast<int>(name.size()), name.data(), errno);
        __GUT_CLOSE_FD(m_fd);
        return false;
    }
    atomic_store(&m_p_parent_dir, p_parent_dir);
    std::memcpy(m_name, name.data(), gk_filename_length);
    m_name[gk_filename_length] = '\0';
    return true;
}

/**
 *  \details    Reads sequentially from offset using positional ::pread64 (avoiding
 *      a separate ::lseek syscall and redundant ::fstat64 size check) until size
 *      bytes are read or EOF is reached.
 */
ssize_t entry::read(const off64_t offset, char* __restrict__ p_buffer, size_t size) noexcept
{
    assert(__GUT_IS_OPEN_FD(m_fd));
    assert(p_buffer != nullptr);

    if (! __GUT_IS_OPEN_FD(m_fd) || ! p_buffer || (offset < 0)) {
        return -1;
    }
    if (size == 0) {
        return 0;
    }

    ssize_t read_size = 0;
    while (size > 0) {
        const ssize_t chunk_size = RETRY_EINTR(::pread64(m_fd, p_buffer + read_size, size, offset + read_size));
        if (chunk_size < 0) {
            GUT_LOG_WARN(m_p_logger, "Failed to read data for entry '%s'. Errno %d", m_name, errno);
            return -1;
        }
        if (chunk_size == 0) {
            break;
        }

        size -= static_cast<size_t>(chunk_size);
        read_size += chunk_size;
    }
    return read_size;
}

bool entry::remove() noexcept
{
    if (m_name[0] == '\0') {
        return false;
    }

    tmp_dir::ptr p_dir = atomic_load(&m_p_parent_dir);
    if (! p_dir) {
        return false;
    }

    const int rc = RETRY_EINTR(::unlinkat(p_dir->fd(), m_name, 0));
    if (rc != 0) {
        GUT_LOG_WARN(m_p_logger, "Failed to unlink entry '%s'. Errno %d", m_name, errno);
        return false;
    }
    close();
    return true;
}

ssize_t entry::size() const noexcept
{
    assert(__GUT_IS_OPEN_FD(m_fd));

    struct ::stat64 info;
    const int rc = RETRY_EINTR(::fstat64(m_fd, &info));
    return (rc == 0) ? info.st_size : -1;
}

bool entry::truncate(const size_t size) noexcept
{
    assert(__GUT_IS_OPEN_FD(m_fd));
    if (! is_alive()) {
        return false;
    }
    const int rc = RETRY_EINTR(::ftruncate(m_fd, size));
    if (rc == 0) {
        if (is_mapped()) {
            unmap();
        }
        return true;
    }
    GUT_LOG_WARN(m_p_logger, "Failed to truncate entry '%s'. Errno %d", m_name, errno);
    return false;
}

void entry::unmap() noexcept
{
    if (m_map_addr) {
        const int rc = RETRY_EINTR(::munmap((void*)m_map_addr, m_map_size));
        if (rc != 0) {
            GUT_LOG_ERROR(m_p_logger, "Failed to unmap for entry '%s'. Errno %d", m_name, errno);
            // \todo Need to do something
        }

        m_map_addr = nullptr;
        m_map_size = 0;
        m_map_offset = 0;
    }
}

ssize_t entry::write(const off64_t offset, const char* __restrict__ p_data, const ssize_t size) noexcept
{
    assert(__GUT_IS_OPEN_FD(m_fd));
    assert(p_data != nullptr);
    assert(offset >= 0);
    assert(size >= 0);

    if (! __GUT_IS_OPEN_FD(m_fd) || ! p_data || (offset < 0) || (size < 0)) {
        return -1;
    }
    if (size == 0) {
        return 0;
    }

    ssize_t total = 0;
    while (total < size) {
        const ssize_t written = RETRY_EINTR(::pwrite64(m_fd, p_data + total, static_cast<size_t>(size - total), offset + total));
        if (written < 0) {
            GUT_LOG_WARN(m_p_logger, "Failed to write data for entry '%s'. Errno %d", m_name, errno);
            return (total > 0) ? total : -1;
        }
        total += written;
    }
    assert(total == size);
    return total;
}

} // namespace details
} // namespace gut
} // namespace wstux
