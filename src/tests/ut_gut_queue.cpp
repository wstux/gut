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

#include <atomic>
#include <filesystem>
#include <functional>
#include <random>
#include <thread>

#include <gtest/gtest.h>

#include "gut/stagequeue.h"

namespace {

namespace gut = ::wstux::gut;
namespace details = gut::details;
namespace fq = gut::details::fq;

static constexpr size_t k_write_threads = 4;
static constexpr size_t k_read_threads = 2;
static constexpr size_t k_items_per_writer = 1000;

class queue_fixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        m_root_path = make_tmp_dir("ut_gut_queue");
        ASSERT_TRUE(std::filesystem::create_directory(m_root_path)) << "Failed to create root directory '" << m_root_path << "'";
    }

    void TearDown() override
    {
        std::filesystem::remove_all(m_root_path);
    }

    void generate_items_in_proc(const std::filesystem::path& queue_path, size_t count)
    {

        gut::stagequeue::ptr p_queue = gut::stagequeue::create_queue(queue_path.string(), []() { return false; });
        ASSERT_TRUE(p_queue);

        for (size_t i = 0; i < count; ++i) {
            gut::stagequeue::item::ptr p_item = p_queue->create();
            ASSERT_TRUE(p_item);
        }
    }

    const std::filesystem::path& root_path() const { return m_root_path; }

    void join_read_workers()
    {
        for (size_t i = k_write_threads; i < m_workers.size(); ++i) {
            m_workers[i].join();
        }
    }

    void join_write_workers()
    {
        for (size_t i = 0; i < k_write_threads; ++i) {
            m_workers[i].join();
        }
    }

    void start_read_workers(const std::function<void()>& fn)
    {
        for (size_t t = 0; t < k_read_threads; ++t) {
            m_workers.emplace_back(fn);
        }
    }

    void start_write_workers(const std::function<void()>& fn)
    {
        for (size_t t = 0; t < k_write_threads; ++t) {
            m_workers.emplace_back(fn);
        }
    }

private:
    static std::filesystem::path make_tmp_dir(const std::string& prefix)
    {
        std::filesystem::path temp_dir = std::filesystem::temp_directory_path();

        std::random_device rd;
        std::mt19937 prng(rd());
        std::uniform_int_distribution<uint32_t> rand_dist;

        std::string rand_hex = std::to_string(rand_dist(prng));
        return temp_dir / (prefix + "_" + rand_hex);
    }

private:
    std::filesystem::path m_root_path;
    std::vector<std::thread> m_workers;
};

} // <anonymous> namespace

TEST_F(queue_fixture, create_item)
{
    std::filesystem::path rqueue_dir = root_path() / "create_ritem";
    std::filesystem::path wqueue_dir = root_path() / "create_witem";
    gut::stagequeue::ptr rq = gut::stagequeue::create_queue(rqueue_dir.string(), []() -> bool { return false; });
    gut::stagequeue::ptr wq = gut::stagequeue::create_queue(wqueue_dir.string(), rq->path(), []() -> bool { return false; });

    gut::stageitem::ptr item1 = wq->create();
    ASSERT_TRUE(item1);
    EXPECT_FALSE(wq->pop(0));

    EXPECT_TRUE(item1->commit());

    ASSERT_TRUE(rq->pop(0));
    EXPECT_FALSE(rq->pop(0));
}

TEST_F(queue_fixture, rollback)
{
    std::filesystem::path rqueue_dir = root_path() / "rollback_ritem";
    std::filesystem::path wqueue_dir = root_path() / "rollback_witem";
    gut::stagequeue::ptr rq = gut::stagequeue::create_queue(rqueue_dir.string(), []() -> bool { return false; });
    gut::stagequeue::ptr wq = gut::stagequeue::create_queue(wqueue_dir.string(), rq->path(), []() -> bool { return false; });

    gut::stageitem::ptr item = wq->create();
    ASSERT_TRUE(item);
    EXPECT_TRUE(item->commit());

    gut::stageitem::ptr ritem = rq->pop(0);
    ASSERT_TRUE(ritem);
    EXPECT_FALSE(rq->pop(0));
    ASSERT_TRUE(ritem->rollback());
    EXPECT_TRUE(rq->pop(0));
}

TEST_F(queue_fixture, create_item_multithreaded)
{
    std::filesystem::path rqueue_dir = root_path() / "create_ritem_multithreaded";
    std::filesystem::path wqueue_dir = root_path() / "create_witem_multithreaded";
    gut::stagequeue::ptr rq = gut::stagequeue::create_queue(rqueue_dir.string(), []() -> bool { return false; });
    gut::stagequeue::ptr wq = gut::stagequeue::create_queue(wqueue_dir.string(), rq->path(), []() -> bool { return false; });

    std::atomic<size_t> total_written{0};
    std::atomic<size_t> total_read{0};

    const std::function<void()> read_fn = [&rq, &total_read]() {
            while (gut::stageitem::ptr r_item = rq->pop(100)) {
                if (r_item->commit()) {
                    total_read.fetch_add(1, std::memory_order_relaxed);
                }
            }
        };

    const std::function<void()> write_fn = [&wq, &total_written]() {
            for (size_t i = 0; i < k_items_per_writer; ++i) {
                if (gut::stageitem::ptr item = wq->create()) {
                    if (item->commit()) {
                        total_written.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        };

    start_write_workers(write_fn);
    start_read_workers(read_fn);

    join_write_workers();
    join_read_workers();

    const size_t expected = k_write_threads * k_items_per_writer;
    EXPECT_EQ(total_written.load(), expected);
    EXPECT_EQ(total_read.load(), expected);
}

TEST_F(queue_fixture, rollback_proc)
{
    constexpr size_t k_items_count = 5;
    std::filesystem::path queue_dir = root_path() / "rollback_proc";
    generate_items_in_proc(queue_dir, k_items_count);

    size_t callback_calls = 0;
    std::function<bool(const gut::stageitem::ptr&)> rollback_fn = [&callback_calls](const gut::stageitem::ptr& p_item) -> bool {
        if (p_item) {
            ++callback_calls;
            return true;
        }
        return false;
    };

    EXPECT_TRUE(gut::stagequeue::rollback(queue_dir.string(), rollback_fn, nullptr, []() { return false; }));
    EXPECT_TRUE(callback_calls == k_items_count) << callback_calls;

    gut::stagequeue::ptr p_queue = gut::stagequeue::create_queue(queue_dir.string(), []() -> bool { return false; });
    size_t popped_count = 0;
    while (gut::stagequeue::item::ptr p_item = p_queue->pop(0)) {
        ++popped_count;
    }
    EXPECT_TRUE(popped_count == k_items_count) << popped_count;
}

TEST_F(queue_fixture, rollback_proc_fails_predicate)
{
    constexpr size_t k_items_count = 4;
    std::filesystem::path queue_dir = root_path() / "rollback_proc_fails_predicate";
    generate_items_in_proc(queue_dir, k_items_count);

    size_t idx = 0;
    std::function<bool(gut::stageitem::ptr&)> rollback_fn = [&idx](gut::stageitem::ptr&) -> bool {
        return (idx++ % 2 == 0);
    };

    EXPECT_FALSE(gut::stagequeue::rollback(queue_dir.string(), rollback_fn, nullptr, []() { return false; }));

    gut::stagequeue::ptr p_queue = gut::stagequeue::create_queue(queue_dir.string(), []() -> bool { return false; });
    size_t popped_count = 0;
    while (gut::stagequeue::item::ptr p_item = p_queue->pop(0)) {
        ++popped_count;
    }
    EXPECT_TRUE(popped_count == 2) << popped_count;
}

TEST_F(queue_fixture, rollback_proc_skips_locked_item)
{
    std::filesystem::path queue_dir = root_path() / "rollback_proc_skips_locked_items";

    gut::stagequeue::ptr p_queue = gut::stagequeue::create_queue(queue_dir.string(), []() -> bool { return false; });

    gut::stagequeue::item::ptr p_item = p_queue->create();
    ASSERT_TRUE(p_item);

    size_t rolled_back = 0;
    std::function<bool(gut::stageitem::ptr&)> rollback_fn = [&rolled_back](gut::stageitem::ptr&) -> bool {
        ++rolled_back;
        return true;
    };
    EXPECT_TRUE(gut::stagequeue::rollback(queue_dir.string(), rollback_fn, nullptr, []() { return false; }));
    EXPECT_TRUE(rolled_back == 0) << rolled_back;
}

TEST_F(queue_fixture, rollback_proc_skips_locked_items)
{
    std::filesystem::path queue_dir = root_path() / "rollback_proc_skips_locked_items";
    generate_items_in_proc(queue_dir, 3);

    gut::stagequeue::ptr p_queue = gut::stagequeue::create_queue(queue_dir.string(), []() -> bool { return false; });

    gut::stagequeue::item::ptr p_item = p_queue->create();
    ASSERT_TRUE(p_item);

    size_t rolled_back = 0;
    std::function<bool(gut::stageitem::ptr&)> rollback_fn = [&rolled_back](gut::stageitem::ptr&) -> bool {
        ++rolled_back;
        return true;
    };
    EXPECT_TRUE(gut::stagequeue::rollback(queue_dir.string(), rollback_fn, nullptr, []() { return false; }));
    EXPECT_TRUE(rolled_back == 3) << rolled_back;
}

TEST_F(queue_fixture, rotation_race)
{
    const std::filesystem::path rqueue_dir = root_path() / "rapid_race_rq";
    const std::filesystem::path wqueue_dir = root_path() / "rapid_race_wq";

    gut::stagequeue::ptr rq = gut::stagequeue::create_queue(rqueue_dir.string(), []() -> bool { return false; });
    gut::stagequeue::ptr wq = gut::stagequeue::create_queue(wqueue_dir.string(), rq->path(), []() -> bool { return false; });
    ASSERT_TRUE(rq);
    ASSERT_TRUE(wq);

    {
        gut::stageitem::ptr init_item = wq->create();
        ASSERT_TRUE(init_item);
        ASSERT_TRUE(init_item->commit());
    }

    std::filesystem::path active_dir;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(rqueue_dir / "input")) {
        if (entry.is_directory() && entry.path().parent_path() != (rqueue_dir / "input")) {
            active_dir = entry.path();
            break;
        }
    }
    ASSERT_FALSE(active_dir.empty());

    for (size_t i = 0; i < 1480; ++i) {
        const std::filesystem::path dummy = active_dir / ("dummy_" + std::to_string(i));
        const int fd = ::open(dummy.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
        if (fd >= 0) {
            ::close(fd);
        }
    }

    constexpr size_t k_ops_per_writer = 250;
    constexpr size_t k_expected_total = k_write_threads * k_ops_per_writer + 1;

    std::atomic<size_t> total_written{1};
    std::atomic<size_t> total_read{0};
    std::atomic<bool> writers_done{false};

    const std::function<void()> write_fn = [&wq, &rqueue_dir, &total_written]() {
        for (size_t i = 0; i < k_ops_per_writer; ++i) {
            gut::stageitem::ptr item = wq->create();
            ASSERT_TRUE(item);
            ASSERT_TRUE(item->commit());
            total_written.fetch_add(1, std::memory_order_relaxed);

            if ((i % 50) == 0) {
                std::filesystem::path latest_active;
                for (const auto& entry : std::filesystem::recursive_directory_iterator(rqueue_dir / "input")) {
                    if (entry.is_directory() && entry.path().parent_path() != (rqueue_dir / "input")) {
                        if (entry.path().filename() > latest_active.filename()) {
                            latest_active = entry.path();
                        }
                    }
                }
                if (! latest_active.empty()) {
                    for (size_t k = 0; k < 1480; ++k) {
                        const std::filesystem::path dummy = latest_active / ("pad_" + std::to_string(k));
                        const int fd = ::open(dummy.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
                        if (fd >= 0) {
                            ::close(fd);
                        }
                    }
                }
            }
        }
    };

    const std::function<void()> read_fn = [&rq, &total_read, &writers_done]() {
        while (true) {
            if (gut::stageitem::ptr r_item = rq->pop(5)) {
                ASSERT_TRUE(r_item->commit());
                total_read.fetch_add(1, std::memory_order_relaxed);
            } else if (writers_done.load(std::memory_order_acquire)) {
                while (gut::stageitem::ptr tail_item = rq->pop(0)) {
                    ASSERT_TRUE(tail_item->commit());
                    total_read.fetch_add(1, std::memory_order_relaxed);
                }
                break;
            }
        }
    };

    start_write_workers(write_fn);
    start_read_workers(read_fn);

    join_write_workers();
    writers_done.store(true, std::memory_order_release);
    join_read_workers();

    EXPECT_EQ(total_written.load(), k_expected_total);
    EXPECT_EQ(total_read.load(), k_expected_total);
}

TEST_F(queue_fixture, custom_pmr_resource)
{
    const std::filesystem::path rqueue_dir = root_path() / "pmr_rq";
    const std::filesystem::path wqueue_dir = root_path() / "pmr_wq";

    alignas(std::max_align_t) std::array<std::byte, 512 * 1024> stack_buffer;
    std::pmr::monotonic_buffer_resource mono_res(
        stack_buffer.data(), stack_buffer.size(), std::pmr::null_memory_resource());

    gut::stagequeue::ptr rq = gut::stagequeue::create_queue(
        rqueue_dir.string(), []() -> bool { return false; }, nullptr, &mono_res);
    gut::stagequeue::ptr wq = gut::stagequeue::create_queue(
        wqueue_dir.string(), rq->path(), []() -> bool { return false; }, nullptr, &mono_res);

    ASSERT_TRUE(rq);
    ASSERT_TRUE(wq);

    constexpr size_t k_items_count = 2000;
    for (size_t i = 0; i < k_items_count; ++i) {
        gut::stageitem::ptr w_item = wq->create();
        ASSERT_TRUE(w_item);
        ASSERT_TRUE(w_item->commit());
    }

    size_t read_count = 0;
    while (gut::stageitem::ptr r_item = rq->pop(0)) {
        ASSERT_TRUE(r_item->commit());
        ++read_count;
    }

    EXPECT_EQ(read_count, k_items_count);
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
