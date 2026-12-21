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

entry::entry(const logging_handler::ptr& p_logger)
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

entry::~entry()
{
    close();
}

void entry::close()
{
    unmap();
    __GUT_CLOSE_FD(m_fd);
    atomic_store(&m_p_parent_dir, tmp_dir::ptr());
}

bool entry::create(const tmp_dir::ptr& p_dir, const std::string_view& name)
{
    if (__GUT_IS_OPEN_FD(m_fd)) {
        return false;
    }
    if (! p_dir || (! name.empty() && name.size() != gk_filename_length)) {
        return false;
    }
    for (size_t i = 0; i < 8 && ! __GUT_IS_OPEN_FD(m_fd); ++i) {
        if (! name.empty()) {
            ::strncpy(m_name, name.data(), gk_filename_length);
        } else {
            generate_name(m_name, gk_filename_buffer_size);
            ::memcpy(m_name + gk_name_length, ".dat", 4);
        }
        m_name[gk_filename_buffer_size - 1] = '\0';

        constexpr int flags = O_CREAT | O_EXCL | O_RDWR | O_NOCTTY | O_CLOEXEC | O_LARGEFILE | O_NOFOLLOW | O_NOATIME;
        constexpr int mode = S_IRUSR | S_IWUSR; // 0600
        m_fd = RETRY_EINTR(::openat(p_dir->fd(), m_name, flags, mode));
        if (m_fd == -1) {
            if (errno != EEXIST) {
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

    return false;
}

bool entry::is_alive() const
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

const void* entry::map(const off64_t offset, const size_t size)
{
    assert(__GUT_IS_OPEN_FD(m_fd));
    if (m_map_addr && (m_map_offset == offset) && (m_map_size == size)) {
        return m_map_addr;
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

bool entry::move(const tmp_dir::ptr& p_new_parent_dir)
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

bool entry::open(const tmp_dir::ptr& p_parent_dir, const std::string_view& name)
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
        GUT_LOG_WARN(m_p_logger, "Failed to open entry '%s'. Errno %d", m_name, errno);
        return false;
    }
    if (! __GUT_LOCK_FD(m_fd, true)) {
        GUT_LOG_WARN(m_p_logger, "Failed to lock entry '%s'. Errno %d", m_name, errno);
        __GUT_CLOSE_FD(m_fd);
        return false;
    }
    atomic_store(&m_p_parent_dir, p_parent_dir);
    ::strncpy(m_name, name.data(), gk_filename_length);
    m_name[gk_filename_buffer_size - 1] = '\0';
    return true;
}

ssize_t entry::read(const off64_t offset, char* p_buffer, size_t size)
{
    assert(p_buffer && size);

    if (offset > entry::size()) {
        return -1;
    }

    if (::lseek(m_fd, offset, SEEK_SET) < 0) {
        GUT_LOG_WARN(m_p_logger, "Failed to seek offset for entry '%s' reading. Errno %d", m_name, errno);
        return -1;
    }

    ssize_t chunk_size = 0;
    ssize_t read_size = 0;
    do {
        chunk_size = ::read(m_fd, &p_buffer[read_size], size);
        if ((chunk_size < 0) && (errno != EINTR)) {
            GUT_LOG_WARN(m_p_logger, "Failed to read data for entry '%s'. Errno %d", m_name, errno);
            return chunk_size;
        }

        if (chunk_size > 0) {
            size -= chunk_size;
            read_size += chunk_size;
        }
    } while ((chunk_size > 0) && (size > 0));
    return read_size;
}

bool entry::remove()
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

ssize_t entry::size() const
{
    assert(__GUT_IS_OPEN_FD(m_fd));

    struct ::stat64 info;
    const int rc = RETRY_EINTR(::fstat64(m_fd, &info));
    return (rc == 0) ? info.st_size : -1;
}

bool entry::truncate(const size_t size)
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

void entry::unmap()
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

ssize_t entry::write(const off64_t offset, const char* p_data, const ssize_t size)
{
    ssize_t total = 0;

    if (! __GUT_IS_OPEN_FD(m_fd)) {
        assert(__GUT_IS_OPEN_FD(m_fd));
        return -1;
    }

    if (offset >= 0) {
        if (::lseek(m_fd, offset, SEEK_SET) < 0) {
            GUT_LOG_WARN(m_p_logger, "Failed to seek offset for entry '%s' writing. Errno %d", m_name, errno);
            return  -1;
        }
    }

    do {
        const ssize_t written = ::write(m_fd, p_data + total, size - total);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            GUT_LOG_WARN(m_p_logger, "Failed to write data for entry '%s'. Errno %d", m_name, errno);
            return total;
        }
        total += written;
    } while (total < size);
    assert(total == size);
    return total;
}

} // namespace details
} // namespace gut
} // namespace wstux
