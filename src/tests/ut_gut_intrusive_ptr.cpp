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

#include <atomic>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "gut/details/utils/intrusive_ptr.h"

namespace {

namespace gut = ::wstux::gut::details;

struct alloc_stats final
{
    std::atomic<int> allocations{0};
    std::atomic<int> deallocations{0};
    std::atomic<int> constructions{0};
    std::atomic<int> destructions{0};
};

template<typename T>
class tracking_allocator
{
public:
    using value_type = T;

    tracking_allocator() noexcept
        : p_stats(nullptr)
    {}
    explicit tracking_allocator(alloc_stats* s) noexcept
        : p_stats(s)
    {}

    template <typename U>
    tracking_allocator(const tracking_allocator<U>& other) noexcept
        : p_stats(other.p_stats)
    {}

    T* allocate(size_t n)
    {
        if (p_stats) {
            p_stats->allocations.fetch_add(1, std::memory_order_relaxed);
        }
        return std::allocator<T>{}.allocate(n);
    }

    void deallocate(T* p, std::size_t n) noexcept
    {
        if (p_stats) {
            p_stats->deallocations.fetch_add(1, std::memory_order_relaxed);
        }
        std::allocator<T>{}.deallocate(p, n);
    }

    template <typename U, typename... Args>
    void construct(U* p, Args&&... args)
    {
        if (p_stats) {
            p_stats->constructions.fetch_add(1, std::memory_order_relaxed);
        }
        new (static_cast<void*>(p)) U(std::forward<Args>(args)...);
    }

    template <typename U>
    void destroy(U* p)
    {
        if (p_stats) {
            p_stats->destructions.fetch_add(1, std::memory_order_relaxed);
        }
        p->~U();
    }

    alloc_stats* p_stats;
};

template <typename T, typename U>
bool operator==(const tracking_allocator<T>& a, const tracking_allocator<U>& b) noexcept { return a.p_stats == b.p_stats; }

template <typename T, typename U>
bool operator!=(const tracking_allocator<T>& a, const tracking_allocator<U>& b) noexcept { return !(a == b); }

template<typename TAllocator = std::allocator<void>>
class object final
{
public:
    explicit object(int val, bool should_throw = false, const TAllocator& alloc = TAllocator())
        : value(val)
        , m_counter(alloc)
    {
        if (should_throw) {
            throw std::runtime_error("Constructor failed");
        }
        alive_count.fetch_add(1, std::memory_order_relaxed);
    }

    object(const object& other)
        : value(other.value)
        , m_counter(other.m_counter)
    {
        alive_count.fetch_add(1, std::memory_order_relaxed);
    }

    ~object()
    {
        alive_count.fetch_sub(1, std::memory_order_relaxed);
    }

    unsigned int use_count() const noexcept
    {
        return m_counter.use_count();
    }

    int value;
    static std::atomic<int> alive_count;

private:
    friend void intrusive_ptr_add_ref(const object* p) noexcept { p->m_counter.add_ref(); }
    friend void intrusive_ptr_release(const object* p) noexcept { p->m_counter.release(p); }

private:
    gut::intrusive_ref_counter<TAllocator> m_counter;
};

template<typename TAllocator>
std::atomic<int> object<TAllocator>::alive_count{0};

using object_dfl = object<>;

class intrusive_ptr_fixture : public ::testing::Test
{
protected:
    void SetUp() override { object_dfl::alive_count.store(0); }

    void TearDown() override { EXPECT_TRUE(object_dfl::alive_count == 0); }
};

} // <anonymous> namespace

TEST_F(intrusive_ptr_fixture, default_construction)
{
    gut::intrusive_ptr<object_dfl> ptr;
    EXPECT_TRUE(ptr.get() == nullptr);
    EXPECT_FALSE(static_cast<bool>(ptr));
    EXPECT_TRUE(! ptr);
}

TEST_F(intrusive_ptr_fixture, make_intrusive)
{
    gut::intrusive_ptr<object_dfl> ptr = gut::make_intrusive<object_dfl>(42);
    ASSERT_TRUE(ptr.get() != nullptr);
    EXPECT_TRUE(static_cast<bool>(ptr));
    EXPECT_FALSE(! ptr);
    EXPECT_TRUE(ptr.use_count() == 1);
    EXPECT_TRUE(ptr->value == 42);
    EXPECT_TRUE((*ptr).value == 42);
    EXPECT_TRUE(object_dfl::alive_count == 1);
}

TEST_F(intrusive_ptr_fixture, copy)
{
    gut::intrusive_ptr<object_dfl> ptr1 = gut::make_intrusive<object_dfl>(10);
    EXPECT_TRUE(ptr1.use_count() == 1);

    gut::intrusive_ptr<object_dfl> ptr2(ptr1);
    EXPECT_TRUE(ptr1.get() == ptr2.get());
    EXPECT_TRUE(ptr1.use_count() == 2);
    EXPECT_TRUE(ptr2.use_count() == 2);

    gut::intrusive_ptr<object_dfl> ptr3;
    ptr3 = ptr1;
    EXPECT_TRUE(ptr1.use_count() == 3);

    gut::intrusive_ptr<object_dfl>& self_ref = ptr3;
    ptr3 = self_ref;
    EXPECT_TRUE(ptr1.use_count() == 3);

    ptr2.reset();
    EXPECT_TRUE(ptr1.use_count() == 2);
    EXPECT_TRUE(object_dfl::alive_count == 1);
}

TEST_F(intrusive_ptr_fixture, move)
{
    gut::intrusive_ptr<object_dfl> ptr1 = gut::make_intrusive<object_dfl>(99);
    object_dfl* raw = ptr1.get();

    gut::intrusive_ptr<object_dfl> ptr2(std::move(ptr1));
    EXPECT_TRUE(ptr1.get() == nullptr);
    EXPECT_TRUE(ptr2.get() == raw);
    EXPECT_TRUE(ptr2.use_count() == 1);

    gut::intrusive_ptr<object_dfl> ptr3;
    ptr3 = std::move(ptr2);
    EXPECT_TRUE(ptr2.get() == nullptr);
    EXPECT_TRUE(ptr3.get() == raw);
    EXPECT_TRUE(ptr3.use_count() == 1);
}

TEST_F(intrusive_ptr_fixture, raw_pointer)
{
    object_dfl* raw1 = new object_dfl(1);
    gut::intrusive_ptr<object_dfl> ptr(raw1);
    EXPECT_TRUE(ptr.use_count() == 1);

    object_dfl* raw2 = new object_dfl(2);
    ptr.reset(raw2);
    EXPECT_TRUE(object_dfl::alive_count == 1);
    EXPECT_TRUE(ptr->value == 2);
    EXPECT_TRUE(ptr.use_count() == 1);

    object_dfl* raw3 = new object_dfl(3);
    ptr = raw3;
    EXPECT_TRUE(object_dfl::alive_count == 1);
    EXPECT_TRUE(ptr->value == 3);

    ptr.reset();
    EXPECT_TRUE(ptr.get() == nullptr);
    EXPECT_TRUE(object_dfl::alive_count == 0);
}

TEST_F(intrusive_ptr_fixture, swap)
{
    gut::intrusive_ptr<object_dfl> ptr1 = gut::make_intrusive<object_dfl>(100);
    gut::intrusive_ptr<object_dfl> ptr2 = gut::make_intrusive<object_dfl>(200);

    ptr1.swap(ptr2);
    EXPECT_TRUE(ptr1->value == 200);
    EXPECT_TRUE(ptr2->value == 100);
    EXPECT_TRUE(ptr1.use_count() == 1);
    EXPECT_TRUE(ptr2.use_count() == 1);
}

TEST_F(intrusive_ptr_fixture, comparison)
{
    gut::intrusive_ptr<object_dfl> ptr1 = gut::make_intrusive<object_dfl>(1);
    gut::intrusive_ptr<object_dfl> ptr2 = ptr1;
    gut::intrusive_ptr<object_dfl> ptr3 = gut::make_intrusive<object_dfl>(2);
    gut::intrusive_ptr<object_dfl> null_ptr;

    EXPECT_TRUE(ptr1 == ptr2);
    EXPECT_FALSE(ptr1 != ptr2);
    EXPECT_TRUE(ptr1 != ptr3);
    EXPECT_FALSE(ptr1 == ptr3);

    EXPECT_TRUE(ptr1 == ptr1.get());
    EXPECT_TRUE(ptr1.get() == ptr1);
    EXPECT_TRUE(ptr1 != ptr3.get());
    EXPECT_TRUE(ptr3.get() != ptr1);

    EXPECT_TRUE(null_ptr.get() == nullptr);
    EXPECT_TRUE(nullptr == null_ptr.get());
    EXPECT_TRUE(ptr1.get() != nullptr);
    EXPECT_TRUE(nullptr != ptr1.get());
}

TEST_F(intrusive_ptr_fixture, const_correctness)
{
    gut::intrusive_ptr<object_dfl> ptr = gut::make_intrusive<object_dfl>(55);
    gut::intrusive_ptr<const object_dfl> const_ptr(ptr);

    EXPECT_TRUE(const_ptr.use_count() == 2);
    EXPECT_TRUE(const_ptr->value == 55);
    EXPECT_TRUE(ptr == const_ptr);
    EXPECT_TRUE(const_ptr == ptr.get());

    ptr.reset();
    EXPECT_TRUE(const_ptr.use_count() == 1);
    const_ptr.reset();
    EXPECT_TRUE(object_dfl::alive_count == 0);
}

TEST_F(intrusive_ptr_fixture, custom_allocator)
{
    alloc_stats stats;
    using custom_alloc = tracking_allocator<void>;
    using custom_obj = object<custom_alloc>;
    custom_alloc alloc(&stats);

    {
        gut::intrusive_ptr<custom_obj> ptr = gut::allocate_intrusive<custom_obj>(alloc, 777, false, alloc);
        EXPECT_TRUE(stats.allocations == 1);
        EXPECT_TRUE(stats.constructions == 1);
        EXPECT_TRUE(stats.deallocations == 0);
        EXPECT_TRUE(ptr->value == 777);
    }
    EXPECT_TRUE(stats.destructions == 1);
    EXPECT_TRUE(stats.deallocations == 1);

    EXPECT_THROW(static_cast<void>(gut::allocate_intrusive<custom_obj>(alloc, 888, true, alloc)), std::runtime_error);

    EXPECT_TRUE(stats.allocations == 2);
    EXPECT_TRUE(stats.constructions == 2);
    EXPECT_TRUE(stats.destructions == 1);
    EXPECT_TRUE(stats.deallocations == 2);
}

TEST_F(intrusive_ptr_fixture, ref_counter)
{
    gut::intrusive_ptr<object_dfl> ptr1 = gut::make_intrusive<object_dfl>(10);
    EXPECT_TRUE(ptr1.use_count() == 1);

    gut::intrusive_ptr<object_dfl> ptr2 = gut::make_intrusive<object_dfl>(*ptr1);
    EXPECT_TRUE(ptr2.use_count() == 1);
    EXPECT_TRUE(ptr2->value == 10);
}

TEST_F(intrusive_ptr_fixture, thread_safety)
{
    gut::intrusive_ptr<object_dfl> shared = gut::make_intrusive<object_dfl>(12345);
    constexpr int num_threads = 8;
    constexpr int iterations = 10000;

    std::vector<std::thread> threads;
    threads.reserve(num_threads);

    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([shared]() {
            for (int j = 0; j < iterations; ++j) {
                gut::intrusive_ptr<object_dfl> local_copy(shared);
                EXPECT_TRUE(local_copy->value == 12345);
            }
        });
    }

    for (std::thread& t : threads) {
        t.join();
    }

    EXPECT_TRUE(shared.use_count() == 1);
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
