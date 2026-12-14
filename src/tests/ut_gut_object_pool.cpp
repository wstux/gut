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

#include <cstdint>
#include <atomic>
#include <list>
#include <stdexcept>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "gut/details/utils/intrusive_ptr.h"
#include "gut/details/utils/object_pool.h"

namespace {

namespace gut = ::wstux::gut::details;
namespace pmr = gut::pmr;

class tracking_mem_resource final : public std::pmr::memory_resource
{
protected:
    void* do_allocate(size_t bytes, size_t alignment) override
    {
        ++alloc_calls;
        allocated_bytes += bytes;
        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    void do_deallocate(void* p, size_t bytes, size_t alignment) override
    {
        ++dealloc_calls;
        allocated_bytes -= bytes;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }

public:
    size_t alloc_calls = 0;
    size_t dealloc_calls = 0;
    size_t allocated_bytes = 0;
};

struct base_node
{
    virtual ~base_node() = default;
    virtual int code() const = 0;
};

struct derived_node final : public base_node
{
    static inline int alive_count = 0;
    int value;

    explicit derived_node(int v, bool should_throw = false)
        : value(v)
    {
        if (should_throw) {
            throw std::runtime_error("Constructor error");
        }
        ++alive_count;
    }

    ~derived_node() override { --alive_count; }

    int code() const override { return value; }
};

class pmr_intrusive_obj
{
public:
    using alloc_type = std::pmr::polymorphic_allocator<void>;

    explicit pmr_intrusive_obj(std::string text)
        : m_text(std::move(text))
    {}

    pmr::intrusive_pmr_ref_counter& ref_counter() noexcept { return m_counter; }
    const std::string& text() const noexcept { return m_text; }
    unsigned int use_count() const noexcept { return m_counter.use_count(); }

private:
    friend void intrusive_ptr_add_ref(const pmr_intrusive_obj* p) noexcept { p->m_counter.add_ref(); }
    friend void intrusive_ptr_release(const pmr_intrusive_obj* p) noexcept { p->m_counter.release(p); }

private:
    pmr::intrusive_pmr_ref_counter m_counter;
    std::string m_text;
};

class object
{
public:
    using pool_type = pmr::object_pool<object>;
    using ref_counter_type = pmr::intrusive_pool_ref_counter<pool_type>;

    static inline std::atomic<int> alive_instances{0};
    static inline std::atomic<int> total_constructed{0};
    static inline std::atomic<int> total_destroyed{0};

    int value;

    explicit object(int v, bool should_throw = false)
        : value(v)
    {
        if (should_throw) {
            throw std::runtime_error("Simulated constructor failure");
        }
        alive_instances.fetch_add(1, std::memory_order_relaxed);
        total_constructed.fetch_add(1, std::memory_order_relaxed);
    }

    ~object()
    {
        alive_instances.fetch_sub(1, std::memory_order_relaxed);
        total_destroyed.fetch_add(1, std::memory_order_relaxed);
    }

    ref_counter_type& ref_counter() noexcept { return m_counter; }
    const ref_counter_type& ref_counter() const noexcept { return m_counter; }

    unsigned int use_count() const noexcept { return m_counter.use_count(); }

private:
    friend void intrusive_ptr_add_ref(const object* ptr) noexcept { ptr->ref_counter().add_ref(); }
    friend void intrusive_ptr_release(const object* ptr) noexcept { ptr->ref_counter().release(ptr); }

private:
    ref_counter_type m_counter;
};

class alignas(64) aligned_object
{
public:
    using pool_type = pmr::object_pool<aligned_object>;
    using ref_counter_type = pmr::intrusive_pool_ref_counter<pool_type>;

    uint64_t data[8]{};

    ref_counter_type& ref_counter() noexcept { return m_counter; }
    const ref_counter_type& ref_counter() const noexcept { return m_counter; }

    unsigned int use_count() const noexcept { return m_counter.use_count(); }

private:
    friend void intrusive_ptr_add_ref(const aligned_object* ptr) noexcept { ptr->ref_counter().add_ref(); }
    friend void intrusive_ptr_release(const aligned_object* ptr) noexcept { ptr->ref_counter().release(ptr); }

private:
    ref_counter_type m_counter;
};

struct plain_object
{
    static inline std::atomic<int> alive_instances{0};

    int id;
    std::string name;

    plain_object(int i, std::string n)
        : id(i)
        , name(std::move(n))
    {
        alive_instances.fetch_add(1, std::memory_order_relaxed);
    }

    ~plain_object() { alive_instances.fetch_sub(1, std::memory_order_relaxed); }
};

class object_pool_fixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        object::alive_instances = 0;
        object::total_constructed = 0;
        object::total_destroyed = 0;
    }

    void TearDown() override { EXPECT_TRUE(object::alive_instances == 0); }
};

} // <anonymous> namespace

TEST(memory_resource_storage, rounds)
{
    pmr::memory_resource_storage<> pool(1, 1, 4);

    EXPECT_TRUE(pool.block_size() >= sizeof(void*));
    EXPECT_TRUE(pool.alignment() >= alignof(void*));
    EXPECT_TRUE(pool.capacity() == 4);
    EXPECT_TRUE(pool.active_count() == 0);
}

TEST(memory_resource_storage, contains)
{
    pmr::memory_resource_storage<> pool(32, 16, 2);

    int stack_var = 42;
    EXPECT_FALSE(pool.contains(&stack_var));
    EXPECT_FALSE(pool.contains(nullptr));

    void* p1 = pool.allocate();
    void* p2 = pool.allocate();
    ASSERT_TRUE(p1 != nullptr);
    ASSERT_TRUE(p2 != nullptr);

    EXPECT_TRUE(pool.contains(p1));
    EXPECT_TRUE(pool.contains(p2));

    std::byte* past_end = static_cast<std::byte*>(p2) + pool.block_size();
    EXPECT_FALSE(pool.contains(past_end));

    pool.deallocate(p1);
    pool.deallocate(p2);
}

TEST(memory_resource_storage, strict_alignment)
{
    constexpr size_t align = 128;
    pmr::memory_resource_storage<> pool(64, align, 8);

    std::vector<void*> blocks;
    for (size_t i = 0; i < 8; ++i) {
        void* ptr = pool.allocate();
        ASSERT_TRUE(ptr != nullptr);
        EXPECT_TRUE(reinterpret_cast<std::uintptr_t>(ptr) % align == 0);
        blocks.push_back(ptr);
    }

    for (void* ptr : blocks) {
        pool.deallocate(ptr);
    }
}

TEST_F(object_pool_fixture, use_count_and_release)
{
    pmr::object_pool<object> pool(2);
    EXPECT_TRUE(pool.capacity() == 2);
    EXPECT_TRUE(pool.active_count() == 0);

    {
        gut::intrusive_ptr<object> p1 = pool.acquire<gut::intrusive_ptr<object>>(10);
        gut::intrusive_ptr<object> p2 = pool.acquire<gut::intrusive_ptr<object>>(20);

        ASSERT_TRUE(p1);
        ASSERT_TRUE(p2);
        ASSERT_TRUE(p1.use_count() == 1);
        ASSERT_TRUE(p2.use_count() == 1);
        ASSERT_TRUE(p1->value == 10);
        ASSERT_TRUE(p2->value == 20);
        ASSERT_TRUE(pool.active_count() == 2);
        ASSERT_TRUE(object::alive_instances == 2);

        {
            gut::intrusive_ptr<const object> p1_const = p1;
            ASSERT_TRUE(p1.use_count() == 2);
            ASSERT_TRUE(p1_const.use_count() == 2);
            ASSERT_TRUE(p1_const->value == 10);
        }

        ASSERT_TRUE(p1.use_count() == 1);
        ASSERT_TRUE(pool.active_count() == 2);
    }

    ASSERT_TRUE(pool.active_count() == 0);
    ASSERT_TRUE(object::alive_instances == 0);
    ASSERT_TRUE(object::total_constructed == 2);
    ASSERT_TRUE(object::total_destroyed == 2);
}

TEST_F(object_pool_fixture, move)
{
    pmr::object_pool<object> pool(1);

    gut::intrusive_ptr<object> p1 = pool.acquire<gut::intrusive_ptr<object>>(42);
    ASSERT_TRUE(p1);
    ASSERT_TRUE(p1.use_count() == 1);

    gut::intrusive_ptr<object> p2 = std::move(p1);
    EXPECT_FALSE(p1);
    ASSERT_TRUE(p2);
    ASSERT_TRUE(p2.use_count() == 1);
    ASSERT_TRUE(pool.active_count() == 1);

    p2.reset();
    EXPECT_FALSE(p2);
    ASSERT_TRUE(pool.active_count() == 0);
}

TEST_F(object_pool_fixture, exhausted)
{
    pmr::object_pool<object> pool(2);

    gut::intrusive_ptr<object> p1 = pool.acquire<gut::intrusive_ptr<object>>(1);
    gut::intrusive_ptr<object> p2 = pool.acquire<gut::intrusive_ptr<object>>(2);
    gut::intrusive_ptr<object> p3 = pool.acquire<gut::intrusive_ptr<object>>(3);

    EXPECT_TRUE(p1);
    EXPECT_TRUE(p2);
    EXPECT_FALSE(p3);
    EXPECT_TRUE(pool.active_count() == 2);
}

TEST_F(object_pool_fixture, reuse)
{
    pmr::object_pool<object> pool(1);

    object* p_raw = nullptr;
    {
        gut::intrusive_ptr<object> p1 = pool.acquire<gut::intrusive_ptr<object>>(100);
        ASSERT_TRUE(p1);
        p_raw = p1.get();
    }

    {
        gut::intrusive_ptr<object> p2 = pool.acquire<gut::intrusive_ptr<object>>(200);
        ASSERT_TRUE(p2);
        EXPECT_TRUE(p2->value == 200);
        EXPECT_TRUE(p2.get() == p_raw);
    }

    EXPECT_TRUE(object::total_constructed == 2);
    EXPECT_TRUE(object::total_destroyed == 2);
}

TEST_F(object_pool_fixture, exception_safety)
{
    pmr::object_pool<object> pool(1);

    EXPECT_THROW(gut::intrusive_ptr<object> p = pool.acquire<gut::intrusive_ptr<object>>(42, true), std::runtime_error);

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(object::alive_instances == 0);

    gut::intrusive_ptr<object> valid_ptr = pool.acquire<gut::intrusive_ptr<object>>(77, false);
    ASSERT_TRUE(valid_ptr);
    EXPECT_TRUE(valid_ptr->value == 77);
    EXPECT_TRUE(pool.active_count() == 1);
}

TEST_F(object_pool_fixture, alignment)
{
    pmr::object_pool<aligned_object> pool(4);
    std::vector<gut::intrusive_ptr<aligned_object>> items;

    for (int i = 0; i < 4; ++i) {
        gut::intrusive_ptr<aligned_object> ptr = pool.acquire<gut::intrusive_ptr<aligned_object>>();
        ASSERT_TRUE(ptr);
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr.get());
        EXPECT_TRUE(addr % alignof(aligned_object) == 0) << "Object at index " << i << " is misaligned";
        items.push_back(std::move(ptr));
    }
}

TEST_F(object_pool_fixture, multithreading)
{
    constexpr size_t pool_capacity = 32;
    constexpr int num_threads = 8;
    constexpr int iterations_per_thread = 5000;

    pmr::object_pool<object> pool(pool_capacity);
    std::vector<std::thread> workers;
    workers.reserve(num_threads);

    for (int t = 0; t < num_threads; ++t) {
        workers.emplace_back([&pool, t]() {
            for (int i = 0; i < iterations_per_thread; ++i) {
                const int expected_val = t * 10000 + i;
                gut::intrusive_ptr<object> ptr = pool.acquire<gut::intrusive_ptr<object>>(expected_val);
                if (ptr) {
                    EXPECT_TRUE(ptr->value == expected_val);
                    gut::intrusive_ptr<object> copy1 = ptr;
                    gut::intrusive_ptr<const object> copy2 = copy1;
                    EXPECT_TRUE(copy2->value == expected_val);
                    EXPECT_TRUE(copy2.use_count() >= 3);
                }
            }
        });
    }

    for (std::thread& w : workers) {
        w.join();
    }

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(object::alive_instances == 0);
}

TEST_F(object_pool_fixture, unique_ptr)
{
    pmr::object_pool<plain_object> pool(2);

    {
        pmr::object_pool<plain_object>::unique_ptr u1 = pool.acquire<pmr::object_pool<plain_object>::unique_ptr>(1, "alpha");
        pmr::object_pool<plain_object>::unique_ptr u2 = pool.acquire<pmr::object_pool<plain_object>::unique_ptr>(2, "beta");
        pmr::object_pool<plain_object>::unique_ptr u3 = pool.acquire<pmr::object_pool<plain_object>::unique_ptr>(3, "gamma");

        ASSERT_TRUE(u1);
        ASSERT_TRUE(u2);
        EXPECT_FALSE(u3);

        EXPECT_TRUE(u1->id == 1);
        EXPECT_TRUE(u1->name == "alpha");
        EXPECT_TRUE(u2->id == 2);
        EXPECT_TRUE(u2->name == "beta");
        EXPECT_TRUE(pool.active_count() == 2);
        EXPECT_TRUE(plain_object::alive_instances == 2);

        pmr::object_pool<plain_object>::unique_ptr u1_moved = std::move(u1);
        EXPECT_FALSE(u1);
        ASSERT_TRUE(u1_moved);
        EXPECT_TRUE(pool.active_count() == 2);
    }

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(plain_object::alive_instances == 0);
}

TEST_F(object_pool_fixture, shared_ptr)
{
    pmr::object_pool<plain_object> pool(2);
    std::weak_ptr<plain_object> weak;

    {
        pmr::object_pool<plain_object>::shared_ptr s1 = pool.acquire<pmr::object_pool<plain_object>::shared_ptr>(10, "shared_item");
        ASSERT_TRUE(s1);
        EXPECT_TRUE(s1.use_count() == 1);
        EXPECT_TRUE(pool.active_count() == 1);

        weak = s1;
        EXPECT_FALSE(weak.expired());

        {
            std::shared_ptr<const plain_object> s2 = s1;
            EXPECT_TRUE(s1.use_count() == 2);
            EXPECT_TRUE(s2->name == "shared_item");
            EXPECT_TRUE(pool.active_count() == 1);
        }

        EXPECT_TRUE(s1.use_count() == 1);
        EXPECT_TRUE(pool.active_count() == 1);
    }

    EXPECT_TRUE(weak.expired());
    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(plain_object::alive_instances == 0);
}

TEST_F(object_pool_fixture, unique_and_shared)
{
    pmr::object_pool<plain_object> pool(2);

    pmr::object_pool<plain_object>::unique_ptr u_ptr = pool.acquire<pmr::object_pool<plain_object>::unique_ptr>(1, "unique");
    pmr::object_pool<plain_object>::shared_ptr s_ptr = pool.acquire<pmr::object_pool<plain_object>::shared_ptr>(2, "shared");

    ASSERT_TRUE(u_ptr);
    ASSERT_TRUE(s_ptr);
    EXPECT_TRUE(pool.active_count() == 2);

    u_ptr.reset();
    EXPECT_TRUE(pool.active_count() == 1);

    pmr::object_pool<plain_object>::shared_ptr s_ptr2 = pool.acquire<pmr::object_pool<plain_object>::shared_ptr>(3, "reused_as_shared");
    ASSERT_TRUE(s_ptr2);
    EXPECT_TRUE(pool.active_count() == 2);
}

TEST(pool_memory_resource, pmr_list)
{
    tracking_mem_resource upstream;

    pmr::pool_memory_resource pool(64, alignof(std::max_align_t), 10, &upstream);

    EXPECT_TRUE(upstream.alloc_calls == 1);

    {
        std::pmr::list<int> list(&pool);

        for (int i = 0; i < 10; ++i) {
            list.push_back(i * 10);
        }

        EXPECT_TRUE(upstream.alloc_calls == 1);
        EXPECT_TRUE(pool.active_count() == 10);

        list.pop_front();
        list.pop_back();
        EXPECT_TRUE(pool.active_count() == 8);
    }

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(upstream.dealloc_calls == 0);
}

TEST(pool_memory_resource, falls_back)
{
    tracking_mem_resource upstream;
    pmr::pool_memory_resource pool(64, alignof(std::max_align_t), 2, &upstream);
    EXPECT_TRUE(upstream.alloc_calls == 1);

    {
        std::pmr::list<int> list(&pool);
        list.push_back(1); // In pool (1/2)
        list.push_back(2); // In pool (2/2)
        EXPECT_TRUE(pool.active_count() == 2);
        EXPECT_TRUE(upstream.alloc_calls == 1);

        list.push_back(3);
        EXPECT_TRUE(pool.active_count() == 2);
        EXPECT_TRUE(upstream.alloc_calls == 2);
    }

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(upstream.dealloc_calls == 1);
}

TEST(pool_memory_resource, falls_back_oversized)
{
    tracking_mem_resource upstream;
    pmr::pool_memory_resource pool(32, alignof(std::max_align_t), 4, &upstream);

    {
        std::pmr::vector<int> vec(&pool);
        vec.reserve(100);
        EXPECT_TRUE(pool.active_count() == 0);
        EXPECT_TRUE(upstream.alloc_calls == 2);
    }

    EXPECT_TRUE(upstream.dealloc_calls == 1);
}

TEST(pool_memory_resource, pmr_map)
{
    tracking_mem_resource upstream;
    pmr::pool_memory_resource pool(128, alignof(std::max_align_t), 16, &upstream);

    {
        std::pmr::map<int, double> map(&pool);
        map.emplace(1, 1.5);
        map.emplace(2, 2.5);
        map.emplace(3, 3.5);
        EXPECT_TRUE(pool.active_count() == 3);

        std::pmr::polymorphic_allocator<int> alloc(&pool);
        std::shared_ptr<int> shared_val = std::allocate_shared<int>(alloc, 999);
        EXPECT_TRUE(*shared_val == 999);
        EXPECT_TRUE(pool.active_count() == 4);
        EXPECT_TRUE(upstream.alloc_calls == 1);
    }

    EXPECT_TRUE(pool.active_count() == 0);
}

TEST(pool_memory_resource, multithreading)
{
    pmr::pool_memory_resource pool(64, alignof(std::max_align_t), 128);
    constexpr int num_threads = 4;

    std::vector<std::thread> workers;
    for (int t = 0; t < num_threads; ++t) {
        workers.emplace_back([&pool, t]() {
            for (int iter = 0; iter < 500; ++iter) {
                std::pmr::list<int> local_list(&pool);
                for (int i = 0; i < 16; ++i) {
                    local_list.push_back(t * 100 + i);
                }
                EXPECT_TRUE(local_list.size() == 16);
                EXPECT_TRUE(pool.active_count() > 0);
            }
        });
    }

    for (std::thread& w : workers) {
        w.join();
    }

    EXPECT_TRUE(pool.active_count() == 0);
}

TEST(pmr_unique_ptr, allocate)
{
    derived_node::alive_count = 0;
    pmr::pool_memory_resource pool(sizeof(derived_node), alignof(derived_node), 4);

    {
        pmr::unique_ptr<derived_node> derived = pmr::allocate_unique<derived_node>(&pool, 77);
        ASSERT_TRUE(derived);
        EXPECT_TRUE(derived->code() == 77);
        EXPECT_TRUE(pool.active_count() == 1);
        EXPECT_TRUE(derived_node::alive_count == 1);

        /*pmr::unique_ptr<base_node> base = std::move(derived);
        EXPECT_FALSE(derived);
        ASSERT_TRUE(base);
        EXPECT_TRUE(base->code() == 77);
        EXPECT_TRUE(pool.active_count() == 1);*/
    }

    EXPECT_TRUE(derived_node::alive_count == 0);
    EXPECT_TRUE(pool.active_count() == 0);
}

TEST(pmr_unique_ptr, exception_safety)
{
    pmr::pool_memory_resource pool(sizeof(derived_node), alignof(derived_node), 2);

    EXPECT_THROW(pmr::unique_ptr<derived_node> ptr = pmr::allocate_unique<derived_node>(&pool, 10, true), std::runtime_error);

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(derived_node::alive_count == 0);
}

TEST(pmr_unique_ptr, existing_intrusive)
{
    pmr::pool_memory_resource pool(sizeof(pmr_intrusive_obj), alignof(pmr_intrusive_obj), 4);
    std::pmr::polymorphic_allocator<pmr_intrusive_obj> alloc(&pool);

    {
        gut::intrusive_ptr<pmr_intrusive_obj> ptr = gut::allocate_intrusive<pmr_intrusive_obj>(alloc, "hello_pmr");
        ASSERT_TRUE(ptr);
        EXPECT_TRUE(ptr->text() == "hello_pmr");
        EXPECT_TRUE(ptr.use_count() == 1);
        EXPECT_TRUE(pool.active_count() == 1);

        pmr::unique_ptr<derived_node> u_ptr = pmr::allocate_unique<derived_node>(alloc, 123);
        ASSERT_TRUE(u_ptr);
        EXPECT_TRUE(pool.active_count() == 2);
    }

    EXPECT_TRUE(pool.active_count() == 0);
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
