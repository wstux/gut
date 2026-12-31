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
#include <chrono>
#include <thread>
#include <type_traits>

#include "gut/details/logging.h"
#include "gut/details/filequeue/head.h"
#include "gut/details/utils/tmp_dir.h"

namespace wstux {
namespace gut {
namespace details {
namespace fq {
namespace {

/**
 *  \brief  Allocates a new tmp_dir from mem_res, creates it on disk, acquires a shared
 *      advisory lock (LOCK_SH), and atomically publishes it into p_dir.
 */
template<typename T>
bool create_tmp_dir(const T& parent, tmp_dir::ptr& p_dir, std::pmr::synchronized_pool_resource& mem_res,
                    const logging_handler::ptr& p_logger)
{
    tmp_dir::ptr p_tmp_dir = pmr::allocate_intrusive<tmp_dir>(&mem_res, parent);
    if (! p_tmp_dir->create() || ! p_tmp_dir->lock(false)) {
        GUT_LOG_ERROR(p_logger, "Failed to create/lock directory '%s'. Errno %d", p_tmp_dir->name().data(), errno);
        return false;
    }

    atomic_store(&p_dir, p_tmp_dir);
    return true;
}

/**
 *  \brief  Checks whether directory is valid and below the 64 KiB metadata size threshold.
 *
 *  \details    In Linux (ext4), directory metadata grows in 4 KiB blocks (ext4_dir_entry_2).
 *      Capping directory size at 64 KiB (16 blocks, ~1500–2000 entries) keeps directory
 *      entries hot in L1/L2 CPU cache, avoids linear scan degradation, and bounds inode
 *      bloat.
 */
bool is_acceptable_dir(const tmp_dir::ptr& p_dir)
{
    /**
     *  \brief  Upper limit of the system directory file size to trigger rotation.
     *  \details    In Linux (ext4), a directory is a special type of file that
     *      stores records of nested files ('ext4_dir_entry_2' structures). The
     *      size of an empty folder is a multiple of the OS memory page size (4 KB).
     *
     *      The 64 KB limit (16 blocks of 4 KB each) is chosen as a balance for
     *      NVMe/SSD storage:
     *      - allows keeping around 1500–2000 paired queue files in a single
     *          directory;
     *      - this volume of metadata fits into the CPU's L1/L2 cache, minimizing
     *          file lookup latencies;
     *      - limits directory inode bloat;
     *      - reduces the frequency of 'mkdir' system calls.
     */
    constexpr size_t k_dir_size_limit = 64 * 1024; // 64 kB

    if (p_dir) {
        return (p_dir->size() < k_dir_size_limit);
    }
    return false;
}

} // <anonymous> namespace

head::head(const directory& nook_dir, std::pmr::synchronized_pool_resource& dir_pool,
           const logging_handler::ptr& p_logger, const std::function<bool()>& is_stop_fn)
    : m_nook_dir(nook_dir)
    , m_p_logger(p_logger)
    , m_is_stop_fn(is_stop_fn)
    , m_dir_pool(dir_pool)
{}

/**
 *  \details    Checks if m_p_active_dir is initialized, valid, and below the metadata
 *      size threshold. If rotation is required or force_rotation is true, creates and
 *      locks a new chronological subdirectory.
 */
tmp_dir::ptr head::get_active_dir(bool force_rotation)
{
    assert(m_nook_dir.is_open());

    if (! force_rotation) {
        tmp_dir::ptr p_active_dir = atomic_load(&m_p_active_dir);
        if (p_active_dir && is_acceptable_dir(p_active_dir)) {
            return p_active_dir;
        }
    }

    return rotate(force_rotation);
}

/**
 *  \details    Acquires mutex and re-checks active directory (double-checked locking)
 *      in case a sibling writer thread already completed rotation while waiting on the
 *      mutex. Otherwise clears active directory, rotates primary directory if it also
 *      reached the size threshold, and retries directory creation up to 100 times with
 *      a 50 ms backoff (releasing mutex during sleep) until successful or is_stop triggers.
 */
tmp_dir::ptr head::rotate(bool force_rotation)
{
    std::unique_lock<std::mutex> lock(m_dir_mutex);

    if (! force_rotation) {
        tmp_dir::ptr p_active_dir = atomic_load(&m_p_active_dir);
        if (p_active_dir && is_acceptable_dir(p_active_dir)) {
            return p_active_dir;
        }
    }

    atomic_store(&m_p_active_dir, tmp_dir::ptr());
    for (size_t i = 0; (i < 100) && ! m_is_stop_fn(); ++i) {
        assert(m_nook_dir.is_open());

        if (is_acceptable_dir(m_p_primary_dir) || create_tmp_dir(m_nook_dir.fd(), m_p_primary_dir, m_dir_pool, m_p_logger)) {
            if (create_tmp_dir(m_p_primary_dir, m_p_active_dir, m_dir_pool, m_p_logger)) {
                break;
            }
        }

        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        lock.lock();
    }

    return atomic_load(&m_p_active_dir);
}

} // namespace fq
} // namespace details
} // namespace gut
} // namespace wstux
