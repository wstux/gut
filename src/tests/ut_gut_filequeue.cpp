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

#include <cstring>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <random>
#include <thread>

#include <gtest/gtest.h>

#include "gut/filequeue.h"

namespace {

namespace gut = ::wstux::gut;

class filequeue_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_root_path = make_tmp_dir("ut_gut_filequeue_" + get_test_name() + "_");
        ASSERT_TRUE(std::filesystem::create_directories(m_root_path)) << "Failed to create root directory '" << m_root_path << "'";
    }

    void TearDown() override
    {
        std::filesystem::remove_all(m_root_path);
    }

    const std::filesystem::path& root_path() const { return m_root_path; }

    bool write_data(wstux::gut::fileitem& item, const std::string& data)
    {
        const ssize_t written = item.write(0, data.data(), static_cast<ssize_t>(data.size()));
        return written == static_cast<ssize_t>(data.size());
    }

    std::string read_data(wstux::gut::fileitem& item)
    {
        const ssize_t sz = item.size();
        if (sz <= 0) {
            return {};
        }
        std::string result(static_cast<std::size_t>(sz), '\0');
        const ssize_t n = item.read(0, result.data(), result.size());
        if (n < 0) {
            return {};
        }
        result.resize(static_cast<std::size_t>(n));
        return result;
    }

private:
    static std::string get_test_name()
    {
        return ::testing::UnitTest::GetInstance()->current_test_info()->test_suite_name();
    }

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
};

template<typename TQueue>
class queue_typed_fixture : public filequeue_fixture {};

struct queue_type_names final
{
    template<typename T>
    static std::string GetName(int)
    {
        if constexpr (std::is_same_v<T, gut::filequeue>) {
            return "filequeue";
        } else {
            return "sink_filequeue";
        }
    }
};

using types = ::testing::Types<wstux::gut::filequeue, wstux::gut::sink_filequeue>;
TYPED_TEST_SUITE(queue_typed_fixture, types, queue_type_names);

} // <anonymous> namespace

TYPED_TEST(queue_typed_fixture, create)
{
    using queue_type = TypeParam;

    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = this->root_path() / "create";

    EXPECT_TRUE(queue_type::create_queue("", is_stop) == nullptr);

    // Incomplete logging_handler (missing callbacks) should be safely ignored
    std::unique_ptr<gut::logging_handler> p_logger = std::make_unique<wstux::gut::logging_handler>();
    queue_dir = this->root_path() / "create_valid";
    typename queue_type::ptr q = queue_type::create_queue(queue_dir.string(), is_stop, std::move(p_logger));
    ASSERT_TRUE(q != nullptr);
    EXPECT_TRUE(q->path() == queue_dir);
}

TYPED_TEST(queue_typed_fixture, push)
{
    using queue_type = TypeParam;

    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = this->root_path() / "push";

    typename queue_type::ptr producer = queue_type::create_queue((queue_dir / "producer").string(), is_stop);
    gut::filequeue::ptr consumer = gut::filequeue::create_queue((queue_dir / "consumer").string(), is_stop);
    gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / "wip").string(), is_stop);
    ASSERT_TRUE(producer != nullptr);
    ASSERT_TRUE(consumer != nullptr);
    ASSERT_TRUE(wip != nullptr);

    typename queue_type::item::ptr p_item = producer->create();
    ASSERT_TRUE(p_item.has_value());
    EXPECT_TRUE(p_item->is_alive());
    ASSERT_TRUE(this->write_data(*p_item, "typed_payload"));
    ASSERT_TRUE(consumer->push(p_item));
    p_item.reset();

    gut::filequeue::item::ptr r_item = consumer->pop(*wip, 0);
    ASSERT_TRUE(r_item.has_value());
    EXPECT_TRUE(r_item->is_alive());
    EXPECT_TRUE(this->read_data(*r_item) == "typed_payload");
    EXPECT_TRUE(r_item->remove());
    EXPECT_FALSE(r_item->is_alive());
    r_item.reset();

    EXPECT_FALSE(consumer->pop(*wip, 0).has_value());
}

TYPED_TEST(queue_typed_fixture, pop)
{
    using queue_type = TypeParam;

    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = this->root_path() / "pop";

    gut::filequeue::ptr inbox = gut::filequeue::create_queue((queue_dir / "inbox").string(), is_stop);
    typename queue_type::ptr target = queue_type::create_queue((queue_dir / "target").string(), is_stop);
    ASSERT_TRUE(inbox != nullptr);
    ASSERT_TRUE(target != nullptr);

    gut::filequeue::item::ptr w_item = inbox->create();
    ASSERT_TRUE(w_item.has_value());
    ASSERT_TRUE(this->write_data(*w_item, "pop_target_payload"));
    ASSERT_TRUE(inbox->push(w_item));
    w_item.reset();

    // Exercises both filequeue::pop(filequeue&, ...) and filequeue::pop(sink_filequeue&, ...)
    typename queue_type::item::ptr p_item = inbox->pop(*target, 0);
    ASSERT_TRUE(p_item.has_value());
    EXPECT_TRUE(this->read_data(*p_item) == "pop_target_payload");
    EXPECT_TRUE(p_item->remove());
}

TYPED_TEST(queue_typed_fixture, memory_resource)
{
    using queue_type = TypeParam;

    const std::function<bool()> is_stop = []() -> bool { return false; };

    // 256 KiB stack arena backed by null_memory_resource(): any global heap fallback throws std::bad_alloc
    alignas(std::max_align_t) std::array<std::byte, 256 * 1024> stack_arena{};
    std::pmr::monotonic_buffer_resource mono_res(stack_arena.data(), stack_arena.size(), std::pmr::null_memory_resource());

    std::filesystem::path queue_dir = this->root_path() / "memory_resource";
    typename queue_type::ptr producer = queue_type::create_queue((queue_dir / "producer").string(), is_stop, nullptr, &mono_res);
    gut::filequeue::ptr consumer = gut::filequeue::create_queue((queue_dir / "consumer").string(), is_stop, nullptr, &mono_res);
    gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / "wip").string(), is_stop, nullptr, &mono_res);
    ASSERT_TRUE(producer != nullptr);
    ASSERT_TRUE(consumer != nullptr);
    ASSERT_TRUE(wip != nullptr);

    for (int i = 0; i < 20; ++i) {
        typename queue_type::item::ptr p_item = producer->create();
        ASSERT_TRUE(p_item.has_value());
        ASSERT_TRUE(this->write_data(*p_item, "pmr_msg_" + std::to_string(i)));
        ASSERT_TRUE(consumer->push(p_item));
    }

    int count = 0;
    while (gut::filequeue::item::ptr p_item = consumer->pop(*wip, 0)) {
        EXPECT_TRUE(p_item->remove());
        ++count;
    }
    EXPECT_TRUE(count == 20);
}

TEST_F(filequeue_fixture, fifo)
{
    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = root_path() / "fifo";

    gut::filequeue::ptr inbox = gut::filequeue::create_queue((queue_dir / "inbox").string(), is_stop);
    gut::filequeue::ptr consumer = gut::filequeue::create_queue((queue_dir / "consumer").string(), is_stop);
    gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / "wip").string(), is_stop);
    ASSERT_TRUE(inbox != nullptr);
    ASSERT_TRUE(wip != nullptr);

    constexpr int k_count = 25;
    for (int i = 0; i < k_count; ++i) {
        gut::fileitem::ptr item = inbox->create();
        ASSERT_TRUE(item.has_value());
        ASSERT_TRUE(write_data(*item, "msg_" + std::to_string(i)));
        ASSERT_TRUE(consumer->push(item));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    for (int i = 0; i < k_count; ++i) {
        gut::fileitem::ptr item = consumer->pop(*wip, 0);
        ASSERT_TRUE(item.has_value()) << "Missing item at index " << i;
        EXPECT_EQ(read_data(*item), "msg_" + std::to_string(i));
        EXPECT_TRUE(item->remove());
    }

    EXPECT_FALSE(inbox->pop(*wip, 0).has_value());
}

TEST_F(filequeue_fixture, working_queue)
{
    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = root_path() / "working_queue";

    gut::filequeue::ptr inbox = gut::filequeue::create_queue((queue_dir / "inbox").string(), is_stop);
    gut::filequeue::ptr proc = gut::filequeue::create_queue((queue_dir / "proc").string(), is_stop);
    gut::sink_filequeue::ptr done = gut::sink_filequeue::create_queue((queue_dir / "done").string(), is_stop);
    ASSERT_TRUE(inbox != nullptr);
    ASSERT_TRUE(proc != nullptr);
    ASSERT_TRUE(done != nullptr);

    {
        gut::fileitem::ptr item = inbox->create();
        ASSERT_TRUE(item.has_value());
        ASSERT_TRUE(write_data(*item, "retryable_task"));
        ASSERT_TRUE(proc->push(item));
    }

    gut::fileitem::ptr item = proc->pop(*proc, 0);
    ASSERT_TRUE(item.has_value());
    EXPECT_EQ(read_data(*item), "retryable_task");

    // Requeue back to inbox
    ASSERT_TRUE(inbox->push(item));
    item.reset();

    gut::fileitem::ptr retried = inbox->pop(*done, 0);
    ASSERT_TRUE(retried.has_value());
    EXPECT_EQ(read_data(*retried), "retryable_task");
    EXPECT_TRUE(retried->remove());
}

TEST_F(filequeue_fixture, truncate)
{
    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = root_path() / "truncate";

    gut::filequeue::ptr q = gut::filequeue::create_queue((queue_dir / "q").string(), is_stop);
    ASSERT_TRUE(q != nullptr);

    gut::fileitem::ptr item = q->create();
    ASSERT_TRUE(item.has_value());
    ASSERT_TRUE(item->size() == 0);
    ASSERT_TRUE(item->map() == nullptr);

    ASSERT_EQ(item->write(0, "Hello, World!", 13), 13);
    ASSERT_EQ(item->write(7, "GUT!!", 5), 5);
    EXPECT_EQ(item->size(), 13);
    EXPECT_EQ(read_data(*item), "Hello, GUT!!!");

    const void* p_full = item->map();
    ASSERT_TRUE(p_full != nullptr);
    EXPECT_TRUE(item->is_mapped());
    EXPECT_EQ(std::memcmp(p_full, "Hello, GUT!!!", 13), 0);

    EXPECT_FALSE(item->remove());

    const void* p_slice = item->map(7, 5);
    ASSERT_TRUE(p_slice != nullptr);
    EXPECT_EQ(std::memcmp(p_slice, "GUT!!", 5), 0);

    EXPECT_TRUE(item->map(10, 10) == nullptr);
    EXPECT_TRUE(item->map(-1, 5) == nullptr);

    item->unmap();
    EXPECT_FALSE(item->is_mapped());

    ASSERT_TRUE(item->truncate(5));
    EXPECT_EQ(item->size(), 5);
    EXPECT_EQ(read_data(*item), "Hello");

    EXPECT_TRUE(item->remove());
    EXPECT_FALSE(item->is_alive());
}

TEST_F(filequeue_fixture, wakeup)
{
    std::atomic_bool stop{false};
    const std::function<bool()> is_stop = [&stop]() { return stop.load(std::memory_order_relaxed); };
    std::filesystem::path queue_dir = root_path() / "truncate";

    gut::filequeue::ptr inbox = gut::filequeue::create_queue((queue_dir / "inbox").string(), is_stop);
    gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / "wip").string(), is_stop);
    ASSERT_TRUE(inbox != nullptr);
    ASSERT_TRUE(wip != nullptr);

    const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    EXPECT_FALSE(inbox->pop(*wip, 30).has_value());

    const std::chrono::milliseconds::rep elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_GE(elapsed_ms, 20);

    std::thread producer([&]() -> void {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        gut::fileitem::ptr item = inbox->create();
        if (item && write_data(*item, "async_wakeup")) {
            (void)inbox->push(item);
        }
    });

    gut::fileitem::ptr item = inbox->pop(*wip, 2000);
    producer.join();

    ASSERT_TRUE(item.has_value());
    EXPECT_EQ(read_data(*item), "async_wakeup");
    EXPECT_TRUE(item->remove());
}

TEST_F(filequeue_fixture, rotation)
{
    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = root_path() / "rotation";

    gut::filequeue::ptr inbox = gut::filequeue::create_queue((queue_dir / "inbox").string(), is_stop);
    gut::filequeue::ptr proc = gut::filequeue::create_queue((queue_dir / "proc").string(), is_stop);
    gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / "wip").string(), is_stop);
    ASSERT_TRUE(inbox != nullptr);
    ASSERT_TRUE(proc != nullptr);
    ASSERT_TRUE(wip != nullptr);

    constexpr int k_total_items = 1500;
    for (int i = 0; i < k_total_items; ++i) {
        gut::fileitem::ptr item = inbox->create();
        ASSERT_TRUE(item.has_value());
        ASSERT_TRUE(write_data(*item, std::to_string(i)));
        ASSERT_TRUE(proc->push(item));
    }

    std::vector<int> received;
    received.reserve(k_total_items);
    while (gut::fileitem::ptr item = proc->pop(*wip, 0)) {
        received.push_back(std::stoi(read_data(*item)));
        EXPECT_TRUE(item->remove());
    }

    ASSERT_EQ(received.size(), static_cast<size_t>(k_total_items));
    std::sort(received.begin(), received.end());
    for (int i = 0; i < k_total_items; ++i) {
        EXPECT_EQ(received[static_cast<size_t>(i)], i);
    }
}

TEST_F(filequeue_fixture, multithreading)
{
    std::atomic_bool stop{false};
    const std::function<bool()> is_stop = [&stop]() -> bool { return stop.load(std::memory_order_relaxed); };
    std::filesystem::path queue_dir = root_path() / "multithreading";

    gut::filequeue::ptr inbox = gut::filequeue::create_queue((queue_dir / "inbox").string(), is_stop);
    ASSERT_TRUE(inbox != nullptr);

    constexpr int k_producers = 4;
    constexpr int k_consumers = 4;
    constexpr int k_per_producer = 150;
    constexpr int k_expected_total = k_producers * k_per_producer;

    std::atomic_int consumed_count{0};
    std::mutex results_mutex;
    std::set<std::string> consumed_payloads;
    std::vector<std::thread> producers;
    for (int p = 0; p < k_producers; ++p) {
        producers.emplace_back([&, p]() -> void {
            gut::sink_filequeue::ptr sink = gut::sink_filequeue::create_queue((queue_dir / "sink").string(), is_stop);
            ASSERT_TRUE(sink != nullptr);
            for (int i = 0; i < k_per_producer; ++i) {
                const std::string payload = "p" + std::to_string(p) + "_m" + std::to_string(i);
                gut::fileitem::ptr item = sink->create();
                ASSERT_TRUE(item.has_value());
                ASSERT_TRUE(write_data(*item, payload));
                ASSERT_TRUE(inbox->push(item));
            }
        });
    }

    std::vector<std::thread> consumers;
    for (int c = 0; c < k_consumers; ++c) {
        consumers.emplace_back([&, c]() -> void {
            gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / ("wip_" + std::to_string(c))).string(), is_stop);
            ASSERT_TRUE(wip != nullptr);
            while ((consumed_count.load(std::memory_order_acquire) < k_expected_total) && ! stop.load()) {
                gut::fileitem::ptr item = inbox->pop(*wip, 20);
                if (! item) {
                    continue;
                }
                std::string body = read_data(*item);
                EXPECT_TRUE(item->remove());
                {
                    std::lock_guard<std::mutex> lock(results_mutex);
                    EXPECT_TRUE(consumed_payloads.insert(std::move(body)).second) << "Duplicate message consumed";
                }
                consumed_count.fetch_add(1, std::memory_order_release);
            }
        });
    }
    for (std::thread& t : producers) {
        t.join();
    }
    for (std::thread& t : consumers) {
        t.join();
    }
    EXPECT_EQ(consumed_count.load(), k_expected_total);
    EXPECT_EQ(consumed_payloads.size(), static_cast<size_t>(k_expected_total));
}

TEST_F(filequeue_fixture, cleanup_garbage)
{
    const std::function<bool()> is_stop = []() -> bool { return false; };
    std::filesystem::path queue_dir = root_path() / "cleanup_garbage";
    {
        gut::filequeue::ptr q = gut::filequeue::create_queue((queue_dir / "q").string(), is_stop);
        ASSERT_TRUE(q != nullptr);

        gut::fileitem::ptr item = q->create();
        ASSERT_TRUE(item.has_value());
        ASSERT_TRUE(write_data(*item, "abandoned_data"));
        ASSERT_TRUE(q->push(item));
    }

    {
        const std::filesystem::path stray = queue_dir / "stray_malformed.tmp";
        FILE* f = ::fopen(stray.c_str(), "w");
        ASSERT_NE(f, nullptr);
        ::fclose(f);
    }

    EXPECT_TRUE(gut::filequeue::cleanup_garbage(0, queue_dir.string(), is_stop, false));
    EXPECT_FALSE(std::filesystem::exists(queue_dir / "stray_malformed.tmp"));
    EXPECT_TRUE(gut::filequeue::cleanup_garbage(0, queue_dir.string(), is_stop, true));

    gut::filequeue::ptr q = gut::filequeue::create_queue((queue_dir / "q").string(), is_stop);
    gut::sink_filequeue::ptr wip = gut::sink_filequeue::create_queue((queue_dir / "wip").string(), is_stop);
    ASSERT_TRUE(q != nullptr);
    ASSERT_TRUE(wip != nullptr);
    EXPECT_FALSE(q->pop(*wip, 0).has_value());
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
