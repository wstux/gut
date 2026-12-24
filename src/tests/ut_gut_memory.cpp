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
#include "gut/details/utils/memory.h"

namespace {

namespace gut = ::wstux::gut::details;
namespace pmr = gut::pmr;

struct object final
{
    static inline int alive_count = 0;
    int value;

    explicit object(int v, bool should_throw = false)
        : value(v)
    {
        if (should_throw) {
            throw std::runtime_error("Constructor error");
        }
        ++alive_count;
    }

    ~object() { --alive_count; }

    int code() const { return value; }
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

} // <anonymous> namespace

TEST(unsynchronized_pool_resource, array_policy)
{
    object::alive_count = 0;
    pmr::unsynchronized_pool_resource<object, 3, pmr::pool_storage_policy::array> pool;

    EXPECT_EQ(pool.capacity(), 3u);
    EXPECT_EQ(pool.active_count(), 0u);
    EXPECT_GE(pool.block_size(), sizeof(object));

    {
        pmr::unique_ptr<object> p1 = pmr::allocate_unique<object>(&pool, 10);
        pmr::unique_ptr<object> p2 = pmr::allocate_unique<object>(&pool, 20);
        pmr::unique_ptr<object> p3 = pmr::allocate_unique<object>(&pool, 30);

        EXPECT_EQ(pool.active_count(), 3u);
        EXPECT_EQ(object::alive_count, 3);

        p2.reset();
        EXPECT_EQ(pool.active_count(), 2u);
        EXPECT_EQ(object::alive_count, 2);

        pmr::unique_ptr<object> p4 = pmr::allocate_unique<object>(&pool, 40);
        ASSERT_TRUE(p4);
        EXPECT_EQ(p4->code(), 40);
        EXPECT_EQ(pool.active_count(), 3u);
    }

    EXPECT_EQ(pool.active_count(), 0u);
    EXPECT_EQ(object::alive_count, 0);
}

TEST(unsynchronized_pool_resource, vector_policy)
{
    object::alive_count = 0;
    pmr::unsynchronized_pool_resource<object, 4, pmr::pool_storage_policy::vector> pool(std::pmr::get_default_resource());

    EXPECT_EQ(pool.capacity(), 4u);
    EXPECT_EQ(pool.active_count(), 0u);

    {
        std::vector<pmr::unique_ptr<object>> items;
        for (int i = 0; i < 4; ++i) {
            items.push_back(pmr::allocate_unique<object>(&pool, i * 10));
        }

        EXPECT_EQ(pool.active_count(), 4u);
        EXPECT_EQ(object::alive_count, 4);

        items.pop_back();
        EXPECT_EQ(pool.active_count(), 3u);

        items.push_back(pmr::allocate_unique<object>(&pool, 999));
        EXPECT_EQ(items.back()->code(), 999);
        EXPECT_EQ(pool.active_count(), 4u);
    }

    EXPECT_EQ(pool.active_count(), 0u);
    EXPECT_EQ(object::alive_count, 0);
}

#ifdef NDEBUG

TEST(unsynchronized_pool_resource, throws_bad_alloc)
{
    pmr::unsynchronized_pool_resource<object, 2, pmr::pool_storage_policy::array> pool;

    pmr::unique_ptr<object> p1 = pmr::allocate_unique<object>(&pool, 1);
    pmr::unique_ptr<object> p2 = pmr::allocate_unique<object>(&pool, 2);
    EXPECT_EQ(pool.active_count(), 2u);

    EXPECT_THROW(pmr::unique_ptr<object> p3 = pmr::allocate_unique<object>(&pool, 3), std::bad_alloc);
    EXPECT_EQ(pool.active_count(), 2u);
}

#else

TEST(unsynchronized_pool_resource_death, asserts_when_exhausted)
{
    pmr::unsynchronized_pool_resource<object, 2, pmr::pool_storage_policy::array> pool;

    pmr::unique_ptr<object> p1 = pmr::allocate_unique<object>(&pool, 1);
    pmr::unique_ptr<object> p2 = pmr::allocate_unique<object>(&pool, 2);

    EXPECT_DEATH(pmr::unique_ptr<object> p3 = pmr::allocate_unique<object>(&pool, 3), "unsynchronized_pool_resource exhausted");
}

#endif

TEST(pmr_unique_ptr, allocate)
{
    object::alive_count = 0;
    pmr::unsynchronized_pool_resource<object, 4, pmr::pool_storage_policy::array> pool;

    {
        pmr::unique_ptr<object> derived = pmr::allocate_unique<object>(&pool, 77);
        ASSERT_TRUE(derived);
        EXPECT_TRUE(derived->code() == 77);
        EXPECT_TRUE(pool.active_count() == 1);
        EXPECT_TRUE(object::alive_count == 1);
    }

    EXPECT_TRUE(object::alive_count == 0);
    EXPECT_TRUE(pool.active_count() == 0);
}

TEST(pmr_unique_ptr, exception_safety)
{
    object::alive_count = 0;
    pmr::unsynchronized_pool_resource<object, 2, pmr::pool_storage_policy::array> pool;

    EXPECT_THROW(pmr::unique_ptr<object> ptr = pmr::allocate_unique<object>(&pool, 10, true), std::runtime_error);

    EXPECT_TRUE(pool.active_count() == 0);
    EXPECT_TRUE(object::alive_count == 0);
}

TEST(pmr_unique_ptr, existing_intrusive)
{
    pmr::unsynchronized_pool_resource<pmr_intrusive_obj, 4, pmr::pool_storage_policy::array> pool;
    std::pmr::polymorphic_allocator<pmr_intrusive_obj> alloc(&pool);

    {
        gut::intrusive_ptr<pmr_intrusive_obj> ptr = pmr::allocate_intrusive<pmr_intrusive_obj>(alloc, "hello_pmr");
        ASSERT_TRUE(ptr);
        EXPECT_EQ(ptr->text(), "hello_pmr");
        EXPECT_EQ(ptr.use_count(), 1u);
        EXPECT_EQ(pool.active_count(), 1u);

        pmr::unique_ptr<pmr_intrusive_obj> u_ptr = pmr::allocate_unique<pmr_intrusive_obj>(alloc, "second_pmr");
        ASSERT_TRUE(u_ptr);
        EXPECT_EQ(u_ptr->text(), "second_pmr");
        EXPECT_EQ(pool.active_count(), 2u);
    }

    EXPECT_TRUE(pool.active_count() == 0);
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
