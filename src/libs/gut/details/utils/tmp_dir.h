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

#ifndef _LIBS_GUT_DETAILS_UTILS_TMP_DIR_H_
#define _LIBS_GUT_DETAILS_UTILS_TMP_DIR_H_

#include <dirent.h>

#include <memory>
#include <string_view>

#include "gut/details/constants.h"
#include "gut/details/utils/intrusive_ptr.h"
#include "gut/details/utils/memory.h"

namespace wstux {
namespace gut {
namespace details {

/**
 *  \brief  RAII handle representing a rotated temporary subdirectory inside a queue stage.
 *
 *  \details    Encapsulates a directory entry with a fixed-length Base64 name opened
 *      relative to a parent directory file descriptor (::openat). Holds an optional
 *      pointer to its parent to guarantee that parent file descriptors remain valid
 *      throughout the lifetime of nested child directories.
 *
 *      Supports non-blocking POSIX advisory locking (::flock) and atomic removal via ::unlinkat.
 */
class tmp_dir final
{
public:
    using ptr = intrusive_ptr<tmp_dir>;

public:
    /// \brief  Creates a new temporary directory descriptor relative to a parent directory descriptor.
    /// \param  parent_fd - open file descriptor of the parent directory (must remain valid until opened).
    explicit tmp_dir(int parent_fd) noexcept;

    /// \brief  Creates a new temporary directory descriptor relative to a managed parent directory.
    /// \param  p_parent - the parent directory (keeps parent descriptor alive).
    explicit tmp_dir(const ptr& p_parent) noexcept;

    /// \brief  Creates a new temporary directory descriptor relative to a parent directory descriptor.
    /// \param  name - directory name.
    /// \param  parent_fd - open file descriptor of the parent directory (must remain valid until opened).
    tmp_dir(const std::string_view& name, int parent_fd) noexcept;

    /// \brief  Creates a new temporary directory descriptor relative to a managed parent directory.
    /// \param  name - directory name.
    /// \param  p_parent - the parent directory (keeps parent descriptor alive).
    tmp_dir(const std::string_view& name, const ptr& p_parent) noexcept;

    /// \brief  Attempts exclusive lock + removal if empty, closes the file descriptor, and releases the parent reference.
    ~tmp_dir() noexcept;

    tmp_dir(const tmp_dir&) = delete;
    tmp_dir& operator=(const tmp_dir&) = delete;
    tmp_dir(tmp_dir&&) = delete;
    tmp_dir& operator=(tmp_dir&&) = delete;

    /// \brief  Closes the directory file descriptor and resets it to -1.
    void close() noexcept;

    /// \brief  Generates a unique name, creates the directory via ::mkdirat(), and opens it.
    /// \return true if the directory was created and opened; false on error.
    bool create() noexcept;

    /// \brief  Returns the underlying POSIX file descriptor of the opened directory.
    /// \return Valid directory file descriptor, or -1 if not open.
    [[nodiscard]] int fd() const noexcept { return m_fd; }

    /// \brief  Checks whether the directory currently holds an open file descriptor.
    /// \return true if directory file descriptor more then -1; false otherwise.
    [[nodiscard]] bool is_open() const noexcept;

    /// \brief  Acquires a non-blocking advisory lock (::flock) on the directory.
    /// \param  is_exclusive - exclusive (LOCK_EX | LOCK_NB) or shared (LOCK_SH | LOCK_NB) lock.
    /// \return true if the lock was acquired; false on error.
    bool lock(bool is_exclusive) const noexcept;

    /// \brief  Queries the last modification timestamp of the directory via ::fstat64().
    /// \return Last modification time in seconds since the Epoch, or -1 on error.
    [[nodiscard]] ::time_t mtime() const noexcept;

    /// \brief  Returns the fixed-length name of this directory.
    /// \return A string view of name.
    [[nodiscard]] std::string_view name() const noexcept { return m_name; }

    /// \brief  Opens the existing directory on disk relative to its parent via ::openat().
    /// \return true if opened successfully; false on error.
    bool open() noexcept;

    /// \brief  Provides access to the intrusive reference counter for intrusive_ptr.
    [[nodiscard]] const pmr::intrusive_pmr_ref_counter& ref_counter() const noexcept { return m_ref_counter; }

    /// \brief  Unlinks the empty directory from its parent via ::unlinkat.
    /// \return true if removed or already absent (ENOENT); false on error.
    bool remove() noexcept;

    /// \brief  Returns the current metadata size of the directory in bytes via ::fstat64().
    /// \return Directory size in bytes, or 0 on error.
    [[nodiscard]] size_t size() const noexcept;

    /// \brief  Returns the current intrusive reference count.
    /// \return Intrusive reference count.
    [[nodiscard]] unsigned int use_count() const noexcept { return m_ref_counter.use_count(); }

private:
    friend void intrusive_ptr_add_ref(const tmp_dir* p) noexcept { p->m_ref_counter.add_ref(); }
    friend void intrusive_ptr_release(const tmp_dir* p) noexcept { p->m_ref_counter.release(p); }

private:
    pmr::intrusive_pmr_ref_counter m_ref_counter;

    const ptr m_p_parent;
    const int m_parent_fd = -1;

    int m_fd = -1;
    char m_name[gk_name_buffer_size];
};

/**
 *  \brief  RAII wrapper around POSIX directory streams.
 *
 *  \details    Provides safe, leak-free iteration over directory entries using ::opendir(),
 *      ::fdopendir(), and ::readdir().
 */
/**
 *  \brief  Non-copyable, non-movable RAII wrapper around POSIX DIR* directory streams.
 *
 *  \details    Duplicates the caller's directory file descriptor via F_DUPFD_CLOEXEC
 *      before calling ::fdopendir(), ensuring the caller retains ownership of the
 *      original descriptor. Automatically resolves DT_UNKNOWN entry types via
 *      ::fstatat().
 */
class dir_reader final
{
public:
    /// \brief  Constructs an unopened directory reader.
    dir_reader() noexcept = default;

    dir_reader(const dir_reader&) = delete;
    dir_reader& operator=(const dir_reader&) = delete;
    dir_reader(dir_reader&& other) noexcept = delete;
    dir_reader& operator=(dir_reader&& other) noexcept = delete;

    /// \brief  Closes the underlying directory stream if open.
    ~dir_reader() noexcept { close(); }

    /// \brief  Closes the active directory stream.
    void close() noexcept;

    /// \brief  Returns the file descriptor associated with the open directory stream.
    /// \return Duplicated directory file descriptor via ::dirfd(), or -1 if not opened.
    [[nodiscard]] int dirfd() const noexcept { return m_p_scanner ? ::dirfd(m_p_scanner) : -1; }

    /// \brief  Checks whether a directory stream is currently open.
    /// \return true if open; false otherwise.
    [[nodiscard]] bool is_opened() const noexcept { return m_p_scanner != nullptr; }

    /// \brief  Opens a directory stream from an existing open directory file descriptor.
    /// \param  fd - valid open directory file descriptor.
    /// \return true if opened successfully; false on error.
    bool opendir(int fd) noexcept;

    /// \brief  Reads the next entry from the open directory stream.
    /// \return Pointer to the next ::dirent, or nullptr on end-of-stream or error.
    [[nodiscard]] struct ::dirent* readdir() const noexcept;

private:
    DIR* m_p_scanner = nullptr;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_TMP_DIR_H_ */
