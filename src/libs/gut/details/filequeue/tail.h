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

#ifndef _LIBS_GUT_DETAILS_FILEQUEUE_TAIL_H_
#define _LIBS_GUT_DETAILS_FILEQUEUE_TAIL_H_

#include <cstring>
#include <array>
#include <memory>
#include <set>
#include <string>
#include <string_view>

#include "gut/logging_handler.h"
#include "gut/details/directory.h"
#include "gut/details/filequeue/cleaner.h"
#include "gut/details/filequeue/notifier.h"
#include "gut/details/utils/flat_map.h"
#include "gut/details/utils/memory.h"
#include "gut/details/utils/tmp_dir.h"

namespace wstux {
namespace gut {
namespace details {
namespace fq {

/**
 *  \brief  Thread-safe chronological reader and K-way merger for the queue's stage.
 *
 *  \details    Monitors the stage nook directory via Linux ::inotify and maintains a
 *      bounded sliding window of active primary_tier instances, backed by a full sorted
 *      pool of discovered primary directory names.
 *
 *      Two-level K-way merge hierarchy:
 *      \code
 *      tail (m_primary_pool + up to 4 open primary_tiers)
 *       └── primary_tier (m_active_pool + up to 16 open active_tiers)
 *            └── active_tier (sorted cache of <item>.dat filenames)
 *      \endcode
 *
 *      Merges items across active tiers in strict chronological order, automatically
 *      evicts exhausted subdirectories to cleaner, and blocks efficiently when the
 *      queue is empty until new filesystem events arrive or the wait timeout expires.
 *
 *  \note   All public member functions are **thread-safe**.
 */
class tail final
{
public:
    /// \brief  Constructs a reading tail bound to the stage nook directory.
    /// \param  nook_dir - absolute path to the target stage directory.
    /// \param  clnr - shared cleaner instance for removing exhausted rotation directories.
    /// \param  dir_pool - synchronized pool resource used to allocate `tmp_dir` instances.
    /// \param  p_mem_res - upstream memory resource backing internal pools.
    /// \param  p_logger - the logging handler pointer.
    /// \param  is_stop_fn - a functor for interrupting operations when an application shuts down.
    tail(const directory& nook_dir, cleaner& clnr, std::pmr::synchronized_pool_resource& dir_pool,
         std::pmr::memory_resource* p_mem_res, const logging_handler::ptr& p_logger,
         const std::function<bool()>& is_stop_fn);

    /// \brief  Unregisters filesystem watches and releases all held directory handles.
    ~tail() noexcept;

    tail(const tail&) = delete;
    tail& operator=(const tail&) = delete;
    tail(tail&&) = delete;
    tail& operator=(tail&&) = delete;

    /// \brief  Retrieves the oldest available item from the disk-based queue.
    /// \param  filename - output string populated with the name of the discovered task file.
    /// \param  p_dir - output pointer populated with the open directory handle containing file.
    /// \param  wait_ms - maximum time to wait for a new item in milliseconds (0 for non-blocking poll).
    /// \return true if an item was successfully retrieved; false otherwise.
    bool get(std::string& filename, tmp_dir::ptr& p_dir, size_t wait_ms);

    /// \brief  Initializes ::inotify monitoring on the root directory and loads existing tiers.
    /// \return true if the watch was registered and initial state loaded; false on error.
    bool start();

private:
    using file_name_t = std::array<char, gk_filename_buffer_size>;
    using dir_name_t  = std::array<char, gk_name_buffer_size>;

    struct fixed_name_less final
    {
        template<size_t N>
        [[nodiscard]] bool operator()(const std::array<char, N>& lhs, const std::array<char, N>& rhs) const noexcept
        {
            return std::memcmp(lhs.data(), rhs.data(), N - 1) < 0;
        }
    };

    static constexpr size_t k_active_dirs_limit = 16;
    static constexpr size_t k_primary_dirs_limit = 4;

    /**
     *  \brief  Leaf-level directory watcher and sorted file cache for a single active subdirectory.
     *
     *  \details    Represents the lowest directory level (active directories) in the two-tier
     *      rotation hierarchy. Monitors incoming regular files via ::inotify (IN_CREATE | IN_MOVED_TO)
     *      and maintains an in-memory lexicographically sorted set of available item filenames,
     *      eliminating repeated directory scans during consumption.
     *
     *  \warning    Class instances are **not thread-safe** and are synchronized externally
     *      by mutex. Also note that move operations are deleted/unsafe if watch desctriptor
     *      opened because the ::inotify callback captures this.
     */
    class active_tier final
    {
    public:
        using ptr = pmr::unique_ptr<active_tier>;

    public:
        /// \brief  Constructs an active tier watcher and loads all existing files from nook directory.
        /// \param  nook_dir - the nook directory.
        /// \param  p_parent_dir - the enclosing primary directory.
        /// \param  p_dir - the opened active directory to monitor.
        /// \param  notifier - the shared ::inotify dispatcher.
        /// \param  p_mem_res - memory resource backing the internal filename set.
        /// \param  p_logger - a pointer to a logging handler.
        active_tier(const directory& nook_dir, const tmp_dir::ptr& p_parent_dir, const tmp_dir::ptr& p_dir,
                    notifier& notifier, std::pmr::memory_resource* p_mem_res, const logging_handler::ptr& p_logger);

        /// \brief  Unregisters the ::inotify watch descriptor if active.
        ~active_tier() noexcept;

        active_tier(const active_tier&) = delete;
        active_tier& operator=(const active_tier&) = delete;
        active_tier(active_tier&&) = delete;
        active_tier& operator=(active_tier&&) = delete;

        /// \brief  Returns the underlying opened directory handle.
        /// \return Current active directory.
        [[nodiscard]] const tmp_dir::ptr& dir() const noexcept { return m_p_dir; }

        /// \brief  Checks whether any unconsumed filenames remain in the in-memory cache.
        /// \return true if the in-memory cache is empty; false otherwise.
        [[nodiscard]] bool empty() const noexcept { return m_files.empty(); }

        /// \brief  Removes the oldest (lexicographically smallest) filename from the cache.
        void pop() noexcept;

        /// \brief Scans active directory and populates in-memory cache with all regular filenames.
        void reload();

        /// \brief  Returns the oldest available filename in this directory without removing it.
        /// \return Reference to the first filename in the in-memory cache.
        [[nodiscard]] std::string_view top() const noexcept { return std::string_view(m_files.begin()->data(), gk_filename_length); }

    private:
        void on_inotify_event(uint32_t mask, const std::string_view& name);

    private:
        tmp_dir::ptr m_p_dir;
        const logging_handler::ptr& m_p_logger;
        notifier& m_notifier;
        int m_wd = -1;
        std::pmr::set<file_name_t, fixed_name_less> m_files;
    };

    /**
     *  \brief  Mid-level directory manager performing K-way merge across bounded active
     *      subdirectories.
     *
     *  \details    Represents a first-level rotation directory. Watches for newly created
     *      active subdirectories via ::inotify, stores all discovered subdirectory names in
     *      the in-memory cache, and keeps at most limit (16) active instances open
     *      simultaneously in a sliding window to conserve file descriptors.
     *
     *      On each get() call, merges the heads of all open active tier instances in
     *      chronological order and evicts exhausted directories to cleaner.
     *
     *  \warning    Not thread-safe (synchronized externally by mutex) and non-movable
     *      because the ::inotify callback captures this.
     */
    class primary_tier final
    {
    public:
        using ptr = pmr::unique_ptr<primary_tier>;

    public:
        /// \brief  Constructs a primary tier manager and scans existing active subdirectories.
        /// \param  parent_dir - reference to the parent directory.
        /// \param  p_dir - the opened primary directory.
        /// \param  notifier - the shared ::inotify dispatcher.
        /// \param  p_mem_res - memory resource backing internal sets and child tier node pools.
        /// \param  dir_pool - synchronized pool resource used to allocate tmp_dir instances.
        /// \param  p_logger - a pointer to a logging handler.
        primary_tier(const directory& parent_dir, const tmp_dir::ptr& p_dir, notifier& notifier,
                     std::pmr::memory_resource* p_mem_res, std::pmr::synchronized_pool_resource& dir_pool,
                     const logging_handler::ptr& p_logger);

        /// \brief  Unregisters the ::inotify watch descriptor and destroys all managed active instances.
        ~primary_tier() noexcept;

        /// \brief  Returns the underlying opened primary directory handle.
        /// \return Current primary directory.
        [[nodiscard]] const tmp_dir::ptr& dir() const noexcept { return m_p_dir; }

        /// \brief  Checks whether both the pending subdirectory pool and all active tiers are empty.
        /// \return true if no subdirectories or files remain in this primary tier; false otherwise.
        [[nodiscard]] bool empty() const noexcept { return m_active_pool.empty() && m_active_tiers.empty(); }

        /// \brief  Retrieves the oldest available item across all managed active subdirectories.
        /// \param  filename - output string populated with the selected item filename.
        /// \param  p_dir - output pointer populated with the open active directory containing file.
        /// \param  clnr - shared cleaner instance for removing exhausted rotation directories.
        /// \return true if an item was retrieved; false if all active tiers are currently empty.
        bool get(std::string& filename, tmp_dir::ptr& p_dir, cleaner& clnr);

        /// \brief  Scans current primary directory and populates in-memory cache with all subdirectory names.
        void reload();

    private:
        using active_tiers_map = flat_map<dir_name_t, active_tier::ptr, k_active_dirs_limit>;

    private:
        void on_inotify_event(uint32_t mask, const std::string_view& name);

    private:
        const directory& m_parent_dir;
        const logging_handler::ptr& m_p_logger;
        tmp_dir::ptr m_p_dir;
        notifier& m_notifier;
        std::pmr::synchronized_pool_resource& m_dir_pool;
        int m_wd = -1;

        std::pmr::set<dir_name_t, fixed_name_less> m_active_pool;
        pmr::unsynchronized_pool_resource<active_tier, tail::k_active_dirs_limit, pmr::pool_storage_policy::array> m_active_tier_pool;
        active_tiers_map m_active_tiers;
    };

    using primary_tiers_map = flat_map<dir_name_t, primary_tier::ptr, k_primary_dirs_limit>;

private:
    void on_inotify_event(uint32_t mask, const std::string_view& name);

    /// \brief Rescans nook directory to recover from ::inotify queue overflows (IN_Q_OVERFLOW)
    ///     and refills the sliding window of active primary tiers.
    bool reload();

private:
    const directory& m_nook_dir;
    const logging_handler::ptr& m_p_logger;
    const std::function<bool()> m_is_stop_fn;

    cleaner& m_cleaner;
    std::pmr::synchronized_pool_resource& m_dir_pool;

    std::mutex m_tail_mutex;
    notifier m_notifier;
    int m_root_wd = -1;

    std::pmr::unsynchronized_pool_resource m_node_pool;
    std::pmr::set<dir_name_t, fixed_name_less> m_primary_pool;
    pmr::unsynchronized_pool_resource<primary_tier, k_primary_dirs_limit, pmr::pool_storage_policy::vector> m_primary_tier_pool;
    primary_tiers_map m_primary_tiers;
};

} // namespace fq
} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_FILEQUEUE_TAIL_H_ */
