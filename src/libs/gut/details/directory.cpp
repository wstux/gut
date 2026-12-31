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

#include <unistd.h>
#include <linux/limits.h> // for PATH_MAX
#include <sys/file.h>
#include <sys/stat.h>

#include <cassert>

#include "gut/details/directory.h"
#include "gut/details/retry_eintr.h"

namespace wstux {
namespace gut {
namespace details {
namespace {

[[nodiscard]] std::pmr::string absolute_path(std::string_view dir_path, std::pmr::memory_resource* p_mem_res)
{
    assert(p_mem_res != nullptr);

    std::pmr::string result(p_mem_res);
    if (! dir_path.empty() && dir_path.front() == '/') {
        result.assign(dir_path.data(), dir_path.size());
        return result;
    }

    char cwd[PATH_MAX];
    if (::getcwd(cwd, sizeof(cwd)) != nullptr) {
        const std::string_view cwd_sv(cwd);
        result.reserve(cwd_sv.size() + 1 + dir_path.size());
        result.append(cwd_sv.data(), cwd_sv.size());
        if (! dir_path.empty()) {
            if (result.back() != '/') {
                result.push_back('/');
            }
            result.append(dir_path.data(), dir_path.size());
        }
    } else {
        result.assign(dir_path.data(), dir_path.size());
    }
    return result;
}

} // <anonymous> namespace

directory::directory(std::string_view dir_path, std::pmr::memory_resource* p_mem_res)
    : m_path(absolute_path(dir_path, p_mem_res))
    , m_fd(-1)
{}

directory::~directory() noexcept
{
    __GUT_CLOSE_FD(m_fd);
}

bool directory::is_open() const noexcept
{
    return __GUT_IS_OPEN_FD(m_fd);
}

bool directory::lock(bool is_exclusive) const noexcept
{
    return __GUT_LOCK_FD(m_fd, is_exclusive);
}

bool directory::open() noexcept
{
    return open_dir(m_fd, AT_FDCWD, m_path.c_str());
}

/**
 *  \details    Wraps ::openat() with RETRY_EINTR and handles two platform fallbacks:
 *      - EINVAL with O_CLOEXEC: older kernels that do not support O_CLOEXEC directly
 *        in openat() fall back to opening without the flag and setting FD_CLOEXEC via
 *        ::fcntl(). If fcntl() fails, the descriptor is closed and -1 is returned.
 *      - EPERM with O_NOATIME: if the calling process does not own the directory and
 *        lacks CAP_FOWNER, retries without O_NOATIME.
 */
int directory::openat(int parent_fd, const std::string_view& dir_name, int flags) noexcept
{
    assert(! dir_name.empty());

    int dir_fd = RETRY_EINTR(::openat(parent_fd, dir_name.data(), flags, 0));
    if (! __GUT_IS_OPEN_FD(dir_fd)) {
        switch (errno) {
        case EINVAL:
            if (flags & O_CLOEXEC) {
                flags &= ~O_CLOEXEC;
                dir_fd = directory::openat(parent_fd, dir_name, flags);
                if (__GUT_IS_OPEN_FD(dir_fd)) {
                    flags = RETRY_EINTR(::fcntl(dir_fd, F_GETFD));
                    if ((flags == -1) || RETRY_EINTR(::fcntl(dir_fd, F_SETFD, FD_CLOEXEC | flags))) {
                        __GUT_CLOSE_FD(dir_fd);
                    }
                }
            }
            break;
        case EPERM:
            if (flags & O_NOATIME) {
                flags &= ~O_NOATIME;
                return directory::openat(parent_fd, dir_name, flags);
            }
            break;
        default:
            break;
        }
    }
    return dir_fd;
}

/**
 *  \details    Idempotently opens directory name relative to parent directory using
 *      standard directory flags (O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOATIME | O_NOCTTY).
 *      If the target directory does not exist (ENOENT), creates it via ::mkdirat()
 *      and retries, tolerating concurrent EEXIST races from sibling workers.
 */
bool directory::open_dir(int& fd, const int parent_fd, const std::string_view& dir_name) noexcept
{
    if(__GUT_IS_OPEN_FD(fd)) {
        return true;
    }
    while (! __GUT_IS_OPEN_FD(fd)) {
        constexpr int openat_flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOATIME | O_NOCTTY;
        fd = directory::openat(parent_fd, dir_name, openat_flags);
        if (__GUT_IS_OPEN_FD(fd)) {
            break;
        }

        assert(errno != EINTR);
        if (errno != ENOENT) {
            return false;
        }
        constexpr int mkdirat_flags = S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH; // 0755
        const int rc = RETRY_EINTR(::mkdirat(parent_fd, dir_name.data(), mkdirat_flags));
        if ((rc != 0) && (errno != EEXIST)) {
            return false;
        }
    }
    assert(__GUT_IS_OPEN_FD(fd));
    return true;
}

void directory::unlock() const noexcept
{
    __GUT_UNLOCK_FD(m_fd);
}

} // namespace details
} // namespace gut
} // namespace wstux
