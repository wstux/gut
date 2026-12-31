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

#include <linux/limits.h> // for PATH_MAX
#include <sys/inotify.h>

#include <time.h>
#include <cassert>
#include <type_traits>

#include "gut/details/logging.h"
#include "gut/details/filequeue/tail.h"

namespace wstux {
namespace gut {
namespace details {
namespace fq {
namespace {

/**
 *  \brief  Copies a fixed-length string view of N characters into a null-terminated std::array.
 */
template<size_t N>
inline std::array<char, N + 1> make_fixed_name(std::string_view sv) noexcept
{
    assert(sv.size() == N);
    std::array<char, N + 1> arr{};
    std::memcpy(arr.data(), sv.data(), N);
    arr[N] = '\0';
    return arr;
}

} // <anonymous> namespace

////////////////////////////////////////////////////////////////////////////////
// class tail::active_tier

/**
 *  \details    Registers an ::inotify watch (IN_CREATE | IN_MOVED_TO) on the active
 *      subdirectory path before scanning its contents via reload(). Registering the
 *      watch prior to scanning closes the race window where a producer moves a file
 *      into the directory between ::readdir() and ::inotify_add_watch().
 */
tail::active_tier::active_tier(const directory& nook_dir, const tmp_dir::ptr& p_parent_dir, const tmp_dir::ptr& p_dir,
                               notifier& notifier, std::pmr::memory_resource* p_mem_res, const logging_handler::ptr& p_logger)
    : m_p_dir(p_dir)
    , m_p_logger(p_logger)
    , m_notifier(notifier)
    , m_files(p_mem_res)
{
    assert(m_p_dir && m_p_dir->is_open());
    assert(p_mem_res != nullptr);

    char path[PATH_MAX];
    const int len = ::snprintf(path, sizeof(path), "%.*s/%.*s/%.*s",
        static_cast<int>(nook_dir.path().size()), nook_dir.path().data(),
        static_cast<int>(p_parent_dir->name().size()), p_parent_dir->name().data(),
        static_cast<int>(m_p_dir->name().size()), m_p_dir->name().data());
    assert(len > 0 && len < static_cast<int>(sizeof(path)));

    if ((len > 0) && (len < static_cast<int>(sizeof(path)))) {
        m_wd = m_notifier.add_watch(path, IN_CREATE | IN_MOVED_TO, this,
            [](void* p_this, uint32_t mask, std::string_view name) -> void {
                static_cast<active_tier*>(p_this)->on_inotify_event(mask, name);
            });
        if (m_wd < 0) {
            GUT_LOG_WARN(m_p_logger, "Failed to add notify to active directory '%s'. Errno %d", path, errno);
        }
    }
    reload();
}

tail::active_tier::~active_tier() noexcept
{
    if (m_wd >= 0) {
        m_notifier.remove_watch(m_wd);
        m_wd = -1;
    }
}

/**
 *  \details    Handles filesystem notifications for this active directory:
 *      - Empty name (IN_Q_OVERFLOW / resync): clears the cached set and rescans
 *        disk.
 *      - IN_CREATE | IN_MOVED_TO with valid filename length: inserts the filename
 *        into files list.
 */
void tail::active_tier::on_inotify_event(uint32_t mask, const std::string_view& name)
{
    if (name.empty()) {
        m_files.clear();
        reload();
    } else if (mask & (IN_CREATE | IN_MOVED_TO) && name.size() == gk_filename_length) {
        m_files.emplace(make_fixed_name<gk_filename_length>(name));
    }
}

void tail::active_tier::pop() noexcept
{
    if (! m_files.empty()) {
        m_files.erase(m_files.begin());
    }
}

/**
 *  \details    Scans the active directory stream and populates files with all regular
 *      entries matching filename length. Logs a warning for unexpected subdirectories
 *      or non-regular entries while skipping '.' and '..'.
 */
void tail::active_tier::reload()
{
    dir_reader scanner;
    if (scanner.opendir(m_p_dir->fd())) {
        while (struct ::dirent* p_ent = scanner.readdir()) {
            const std::string_view name = p_ent->d_name;
            if ((name == ".") || (name == "..")) {
                continue;
            }

            if (p_ent->d_type == DT_REG) {
                if (name.size() == gk_filename_length) {
                    m_files.emplace(make_fixed_name<gk_filename_length>(name));
                }
            } else {
                GUT_LOG_WARN(m_p_logger, "Unexpected file '%s' in active directory '%s'", p_ent->d_name, m_p_dir->name().data());
            }
        }
        scanner.close();
    }
}

////////////////////////////////////////////////////////////////////////////////
// class tail::primary_tier

/**
 *  \details    Registers an ::inotify watch (IN_CREATE | IN_MOVED_TO) on the primary
 *      rotation directory prior to scanning existing active subdirectories via reload(),
 *      preventing missed directory creation events between ::readdir() and
 *      ::inotify_add_watch().
 */
tail::primary_tier::primary_tier(const directory& parent_dir, const tmp_dir::ptr& p_dir, notifier& notifier,
                                 std::pmr::memory_resource* p_mem_res, std::pmr::synchronized_pool_resource& dir_pool,
                                 const logging_handler::ptr& p_logger)
    : m_parent_dir(parent_dir)
    , m_p_logger(p_logger)
    , m_p_dir(p_dir)
    , m_notifier(notifier)
    , m_dir_pool(dir_pool)
    , m_wd(-1)
    , m_active_pool(p_mem_res)
{
    assert(m_p_dir && m_p_dir->is_open());
    assert(p_mem_res != nullptr);

    char path[PATH_MAX];
    const int len = ::snprintf(path, sizeof(path), "%.*s/%.*s",
        static_cast<int>(parent_dir.path().size()), parent_dir.path().data(),
        static_cast<int>(m_p_dir->name().size()), m_p_dir->name().data());
    assert(len > 0 && len < static_cast<int>(sizeof(path)));

    if ((len > 0) && (len < static_cast<int>(sizeof(path)))) {
        m_wd = m_notifier.add_watch(path, IN_CREATE | IN_MOVED_TO, this,
            [](void* p_this, uint32_t mask, std::string_view name) -> void {
                static_cast<primary_tier*>(p_this)->on_inotify_event(mask, name);
            });
        if (m_wd < 0) {
            GUT_LOG_WARN(m_p_logger, "Failed to add notify to primary directory '%s'. Errno %d", path, errno);
        }
    }
    reload();
}

tail::primary_tier::~primary_tier() noexcept
{
    if (m_wd >= 0) {
        m_notifier.remove_watch(m_wd);
        m_wd = -1;
    }
}

/**
 *  \details    Refills the active tiers sliding window from pool up to limit, performs a K-way
 *      merge across top() filenames of open tiers, pops the winning entry, and evicts any
 *      exhausted active directory to cleaner if not locked by a writer.
 *
 *      Executes three steps:
 *      1. **Sliding-window refill:** Opens pending subdirectories from active pool
 *         up to active directories limit (16), acquiring LOCK_SH. If a newly opened
 *         subdirectory is already empty and upgrades cleanly to LOCK_EX (no active
 *         writers) with still no files after a final reload(), immediately hands it
 *         off to cleaner.
 *      2. **K-way merge:** Scans all open active tier heads to select the
 *         lexicographically smallest (oldest) filename.
 *      3. **Exhausted tier eviction:** Pops the selected item; if that active tier
 *         becomes empty, upgrades its lock to LOCK_EX and performs one last reload()
 *         to rule out in-flight commits before evicting it to cleaner.
 */
bool tail::primary_tier::get(std::string& filename, tmp_dir::ptr& p_dir, cleaner& clnr)
{
    while (m_active_tiers.size() < tail::k_active_dirs_limit && ! m_active_pool.empty()) {
        const dir_name_t active_dir_name = *m_active_pool.begin();
        m_active_pool.erase(m_active_pool.begin());

        if (m_active_tiers.find(active_dir_name) != m_active_tiers.end()) {
            continue;
        }

        const std::string_view active_dir_sv(active_dir_name.data(), gk_name_length);
        tmp_dir::ptr p_active_dir = pmr::allocate_intrusive<tmp_dir>(&m_dir_pool, active_dir_sv, m_p_dir);
        if (p_active_dir->open() && p_active_dir->lock(false)) {
            active_tier::ptr p_child =
                pmr::allocate_unique<active_tier>(&m_active_tier_pool, m_parent_dir, m_p_dir, p_active_dir,
                                                  m_notifier, m_active_pool.get_allocator().resource(), m_p_logger);
            if (! p_child->empty() || ! p_active_dir->lock(true)) {
                m_active_tiers.emplace(active_dir_name, std::move(p_child));
            } else {
                p_child->reload();
                if (! p_child->empty()) {
                    p_active_dir->lock(false);
                    m_active_tiers.emplace(active_dir_name, std::move(p_child));
                } else {
                    clnr.push(p_active_dir);
                }
            }
        }
    }

    // K-way merge across open active tiers
    active_tiers_map::iterator cur_it = m_active_tiers.end();
    for (active_tiers_map::iterator it = m_active_tiers.begin(); it != m_active_tiers.end(); ++it) {
        if (! it->second->empty() && ((cur_it == m_active_tiers.end()) || it->second->top() < cur_it->second->top())) {
            cur_it = it;
        }
    }

    if (cur_it != m_active_tiers.end()) {
        filename = cur_it->second->top();
        p_dir = cur_it->second->dir();
        cur_it->second->pop();

        if (cur_it->second->empty()) {
            if (cur_it->second->dir()->lock(true)) {
                cur_it->second->reload();
                if (cur_it->second->empty()) {
                    clnr.push(cur_it->second->dir());
                    m_active_tiers.erase(cur_it);
                } else {
                    cur_it->second->dir()->lock(false);
                }
            }
        }
        return true;
    }
    return false;
}

/**
 *  \details    Handles ::inotify events for this primary directory:
 *      - Empty name: clears active pool and rescans disk.
 *      - IN_CREATE | IN_MOVED_TO with valid name length: enqueues the new active
 *        subdirectory name.
 */
void tail::primary_tier::on_inotify_event(uint32_t mask, const std::string_view& name)
{
    if (name.empty()) {
        m_active_pool.clear();
        reload();
    } else if (mask & (IN_CREATE | IN_MOVED_TO) && name.size() == gk_name_length) {
        m_active_pool.emplace(make_fixed_name<gk_name_length>(name));
    }
}

void tail::primary_tier::reload()
{
    dir_reader scanner;
    if (scanner.opendir(m_p_dir->fd())) {
        while (struct ::dirent* p_ent = scanner.readdir()) {
            const std::string_view name = p_ent->d_name;
            if ((name == ".") || (name == "..")) {
                continue;
            }

            if (p_ent->d_type == DT_DIR) {
                if (name.size() == gk_name_length) {
                    m_active_pool.emplace(make_fixed_name<gk_name_length>(name));
                }
            } else {
                GUT_LOG_WARN(m_p_logger, "Unexpected file '%s' in primary directory '%s'", p_ent->d_name, m_p_dir->name().data());
            }
        }
        scanner.close();
    }
}

////////////////////////////////////////////////////////////////////////////////
// class tail

tail::tail(const directory& nook_dir, cleaner& clnr, std::pmr::synchronized_pool_resource& dir_pool,
           std::pmr::memory_resource* p_mem_res, const logging_handler::ptr& p_logger,
           const std::function<bool()>& is_stop_fn)
    : m_nook_dir(nook_dir)
    , m_p_logger(p_logger)
    , m_is_stop_fn(is_stop_fn)
    , m_cleaner(clnr)
    , m_dir_pool(dir_pool)
    , m_root_wd(-1)
    , m_node_pool(std::pmr::pool_options{/*max_blocks_per_chunk*/4096, /*largest_required_pool_block*/64}, p_mem_res)
    , m_primary_pool(&m_node_pool)
    , m_primary_tier_pool(p_mem_res)
{
    static_assert(notifier::k_max_watches == (1 + k_primary_dirs_limit + k_primary_dirs_limit * k_active_dirs_limit));
    assert(p_mem_res != nullptr);
}

tail::~tail() noexcept
{
    if (m_root_wd >= 0) {
        m_notifier.remove_watch(m_root_wd);
    }
}

/**
 *  \details    Queries active primary tiers in chronological order. If no items are
 *      currently cached, drains pending ::inotify events or sleeps up to wait_ms
 *      milliseconds waiting for new files or subdirectories to appear. Exhausted tiers
 *      are evicted to cleaner and replaced from m_primary_pool.
 *
 *      Queries active primary tiers in chronological order under mutex:
 *      1. Drains any pending ::inotify events without blocking (fetch(0)).
 *      2. Refills the sliding window primary tiers up to primary directories limit (4)
 *         from primary pool, opening each directory with a shared advisory lock.
 *      3. Iterates over open primary tiers instances in ascending key order, returning
 *         the oldest available item. Any tier that becomes completely empty is upgraded
 *         to LOCK_EX, re-checked via reload, and evicted to cleaner.
 *      4. If no item is ready and 'wait_ms > 0', unlocks mutex while blocking in
 *         wait (only ioctl/poll runs unlocked), re-acquires the lock, dispatches ready
 *          events via notifier::fetch(), and performs one final pass.
 */
bool tail::get(std::string& filename, tmp_dir::ptr& p_dir, size_t wait_ms)
{
    assert(m_nook_dir.is_open());
    if (! m_nook_dir.is_open()) {
        return false;
    }

    std::unique_lock<std::mutex> lock(m_tail_mutex);

    m_notifier.fetch(0);
    while (! m_is_stop_fn()) {
        while (m_primary_tiers.size() < k_primary_dirs_limit && ! m_primary_pool.empty()) {
            const dir_name_t primary_name = *m_primary_pool.begin();
            m_primary_pool.erase(m_primary_pool.begin());

            if (m_primary_tiers.find(primary_name) != m_primary_tiers.end()) {
                continue;
            }

            const std::string_view primary_sv(primary_name.data(), gk_name_length);
            tmp_dir::ptr p_primary_dir = pmr::allocate_intrusive<tmp_dir>(&m_dir_pool, primary_sv, m_nook_dir.fd());
            if (p_primary_dir->open() && p_primary_dir->lock(false)) {
                primary_tier::ptr p_tier =
                    pmr::allocate_unique<primary_tier>(&m_primary_tier_pool, m_nook_dir, p_primary_dir,
                                                       m_notifier, &m_node_pool, m_dir_pool, m_p_logger);
                assert(p_tier && "Primary tier pool exhausted");
                m_primary_tiers.emplace(primary_name, std::move(p_tier));
            }
        }

        // K-way merge across open primary tiers
        for (primary_tiers_map::iterator it = m_primary_tiers.begin(); it != m_primary_tiers.end();) {
            if (it->second->get(filename, p_dir, m_cleaner)) {
                return true;
            }

            if (it->second->empty()) {
                const tmp_dir::ptr& target_dir = it->second->dir();
                if (target_dir->lock(true)) {
                    it->second->reload();
                    if (it->second->empty()) {
                        m_cleaner.push(target_dir);
                        it = m_primary_tiers.erase(it);
                    } else {
                        target_dir->lock(false);
                        ++it;
                    }
                } else {
                    ++it;
                }
            } else {
                ++it;
            }
        }

        if (wait_ms > 0) {
            lock.unlock();
            const bool rc = m_notifier.wait(wait_ms);
            lock.lock();

            if (rc) {
                m_notifier.fetch();
            }

            wait_ms = 0;
            continue;
        }

        return false;
    }
    return false;
}

/**
 *  \details    Handles ::inotify events on nook directory:
 *      - Empty name: clears primary pool and rescans disk.
 *      - IN_CREATE | IN_MOVED_TO with valid name length: enqueues the new primary
 *        directory name.
 */
void tail::on_inotify_event(uint32_t mask, const std::string_view& name)
{
    if (name.empty()) {
        m_primary_pool.clear();
        reload();
    } else if (mask & (IN_CREATE | IN_MOVED_TO) && name.size() == gk_name_length) {
        m_primary_pool.emplace(make_fixed_name<gk_name_length>(name));
    }
}

bool tail::reload()
{
    dir_reader scanner;
    if (scanner.opendir(m_nook_dir.fd())) {
        while (struct ::dirent* p_ent = scanner.readdir()) {
            const std::string_view name = p_ent->d_name;
            if ((name == ".") || (name == "..")) {
                continue;
            }

            if (p_ent->d_type == DT_DIR) {
                if (name.size() == gk_name_length) {
                    m_primary_pool.emplace(make_fixed_name<gk_name_length>(name));
                }
            } else {
                GUT_LOG_WARN(m_p_logger, "Unexpected file '%s' in nook directory '%s'", p_ent->d_name, m_nook_dir.path().data());
            }
        }
        scanner.close();
        return true;
    }
    GUT_LOG_ERROR(m_p_logger, "Failed to opendir '%s'", m_nook_dir.path().data());
    return false;
}

/**
 *  \details Registers a watch on m_nook_dir for subdirectory creation/moves and populates
 *      the initial m_primary_pool and active m_primary_tiers sliding window.
 */
bool tail::start()
{
    assert(m_root_wd == -1);

    m_root_wd = m_notifier.add_watch(m_nook_dir.path(), IN_CREATE | IN_MOVED_TO, this,
        [](void* p_this, uint32_t mask, std::string_view name) -> void {
            static_cast<tail*>(p_this)->on_inotify_event(mask, name);
        });
    if (m_root_wd < 0) {
        GUT_LOG_WARN(m_p_logger, "Failed to add notify to directory '%s'. Errno %d", m_nook_dir.path().data(), errno);
        return false;
    }
    return reload();
}

} // namespace fq
} // namespace details
} // namespace gut
} // namespace wstux
