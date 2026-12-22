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

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "gut/details/utils/flat_map.h"

namespace {

namespace gut = ::wstux::gut::details;

struct lifecycle_tracker final
{
    static inline int alive_count = 0;
    static inline int construct_count = 0;
    static inline int destruct_count = 0;

    int value = 0;

    explicit lifecycle_tracker(int v) noexcept
        : value(v)
    {
        ++alive_count;
        ++construct_count;
    }

    lifecycle_tracker(const lifecycle_tracker& other) noexcept
        : value(other.value)
    {
        ++alive_count;
        ++construct_count;
    }

    lifecycle_tracker(lifecycle_tracker&& other) noexcept
        : value(other.value)
    {
        other.value = -1;
        ++alive_count;
        ++construct_count;
    }

    lifecycle_tracker& operator=(const lifecycle_tracker&) noexcept = default;
    lifecycle_tracker& operator=(lifecycle_tracker&& other) noexcept
    {
        if (this != &other) {
            value = other.value;
            other.value = -1;
        }
        return *this;
    }

    ~lifecycle_tracker() noexcept
    {
        --alive_count;
        ++destruct_count;
    }

    static void reset() noexcept
    {
        alive_count = 0;
        construct_count = 0;
        destruct_count = 0;
    }
};

} // <anonymous> namespace

TEST(flat_map, initial_state)
{
    gut::flat_map<std::string, int, 4> map;

    EXPECT_TRUE(map.empty());
    EXPECT_FALSE(map.full());
    EXPECT_EQ(map.size(), 0u);
    EXPECT_EQ(map.capacity(), 4u);
    EXPECT_EQ(map.begin(), map.end());
    EXPECT_EQ(map.find("missing"), map.end());
}

TEST(flat_map, emplace)
{
    gut::flat_map<std::string, int, 8> map;

    auto [it1, ok1] = map.emplace("charlie", 3);
    ASSERT_TRUE(ok1);
    EXPECT_EQ(it1->first, "charlie");
    EXPECT_EQ(it1->second, 3);

    auto [it2, ok2] = map.emplace("alpha", 1);
    ASSERT_TRUE(ok2);
    EXPECT_EQ(it2->first, "alpha");

    auto [it3, ok3] = map.emplace("echo", 5);
    ASSERT_TRUE(ok3);
    EXPECT_EQ(it3->first, "echo");

    auto [it4, ok4] = map.emplace("bravo", 2);
    ASSERT_TRUE(ok4);
    EXPECT_EQ(it4->first, "bravo");

    auto [it5, ok5] = map.emplace("delta", 4);
    ASSERT_TRUE(ok5);
    EXPECT_EQ(it5->first, "delta");

    EXPECT_EQ(map.size(), 5u);

    std::vector<std::string> keys;
    std::vector<int> values;
    for (const auto& [k, v] : map) {
        keys.push_back(k);
        values.push_back(v);
    }

    EXPECT_EQ(keys, (std::vector<std::string>{"alpha", "bravo", "charlie", "delta", "echo"}));
    EXPECT_EQ(values, (std::vector<int>{1, 2, 3, 4, 5}));
}

TEST(flat_map, reject_duplicates)
{
    gut::flat_map<std::string, int, 4> map;

    auto [it1, ok1] = map.emplace("key_a", 10);
    EXPECT_TRUE(ok1);
    EXPECT_EQ(it1->second, 10);

    auto [it2, ok2] = map.emplace("key_b", 20);
    EXPECT_TRUE(ok2);

    auto [dup1, dup_ok1] = map.emplace("key_a", 999);
    EXPECT_FALSE(dup_ok1);
    EXPECT_EQ(dup1, map.find("key_a"));
    EXPECT_EQ(dup1->second, 10);

    auto [dup2, dup_ok2] = map.emplace("key_b", 888);
    EXPECT_FALSE(dup_ok2);
    EXPECT_EQ(dup2, map.find("key_b"));
    EXPECT_EQ(dup2->second, 20);

    EXPECT_EQ(map.size(), 2u);
}

TEST(flat_map, find)
{
    gut::flat_map<std::string, int, 4> map;
    map.emplace("dir_01", 100);
    map.emplace("dir_03", 300);
    map.emplace("dir_05", 500);

    const gut::flat_map<std::string, int, 4>& cmap = map;

    std::string_view sv_found = "dir_03";
    gut::flat_map<std::string, int, 4>::const_iterator it = cmap.find(sv_found);
    ASSERT_NE(it, cmap.cend());
    EXPECT_EQ(it->second, 300);

    EXPECT_EQ(cmap.find(std::string_view("dir_00")), cmap.cend());
    EXPECT_EQ(cmap.find(std::string_view("dir_02")), cmap.cend());
    EXPECT_EQ(cmap.find(std::string_view("dir_09")), cmap.cend());
}

TEST(flat_map, erase)
{
    gut::flat_map<std::string, int, 5> map;
    map.emplace("a", 1);
    map.emplace("b", 2);
    map.emplace("c", 3);
    map.emplace("d", 4);
    map.emplace("e", 5);

    gut::flat_map<std::string, int, 5>::iterator it_c = map.find("c");
    ASSERT_NE(it_c, map.end());
    gut::flat_map<std::string, int, 5>::iterator next_it = map.erase(it_c);
    ASSERT_NE(next_it, map.end());
    EXPECT_EQ(next_it->first, "d");
    EXPECT_EQ(map.size(), 4u);

    next_it = map.erase(map.begin());
    EXPECT_EQ(next_it->first, "b");
    EXPECT_EQ(map.size(), 3u);

    gut::flat_map<std::string, int, 5>::iterator last_it = map.find("e");
    ASSERT_NE(last_it, map.end());
    next_it = map.erase(last_it);
    EXPECT_EQ(next_it, map.end());
    EXPECT_EQ(map.size(), 2u);

    for (gut::flat_map<std::string, int, 5>::iterator it = map.begin(); it != map.end();) {
        if (it->first == "b" || it->first == "d") {
            it = map.erase(it);
        } else {
            ++it;
        }
    }

    EXPECT_TRUE(map.empty());
    EXPECT_EQ(map.size(), 0u);
}

TEST(flat_map, move_values)
{
    gut::flat_map<std::string, std::unique_ptr<int>, 4> map;

    map.emplace("b", std::make_unique<int>(20));
    map.emplace("a", std::make_unique<int>(10));
    map.emplace("c", std::make_unique<int>(30));

    ASSERT_EQ(map.size(), 3u);
    EXPECT_EQ(*map.find("a")->second, 10);
    EXPECT_EQ(*map.find("b")->second, 20);
    EXPECT_EQ(*map.find("c")->second, 30);

    map.erase(map.find("b"));
    ASSERT_EQ(map.size(), 2u);
    EXPECT_EQ(*map.find("a")->second, 10);
    EXPECT_EQ(*map.find("c")->second, 30);
}

TEST(flat_map, full_capacity)
{
    gut::flat_map<int, int, 3> map;

    EXPECT_TRUE(map.emplace(20, 2).second);
    EXPECT_TRUE(map.emplace(10, 1).second);
    EXPECT_TRUE(map.emplace(30, 3).second);

    EXPECT_TRUE(map.full());
    EXPECT_EQ(map.size(), 3u);

    auto [dup_it, dup_ok] = map.emplace(20, 200);
    EXPECT_FALSE(dup_ok);
    EXPECT_EQ(dup_it->second, 2);

    map.clear();
    EXPECT_TRUE(map.empty());
    EXPECT_FALSE(map.full());
    EXPECT_EQ(map.size(), 0u);

    EXPECT_TRUE(map.emplace(5, 50).second);
    EXPECT_EQ(map.size(), 1u);
}

#ifndef NDEBUG
TEST(flat_map, emplace_assert)
{
    gut::flat_map<int, int, 2> map;
    map.emplace(1, 10);
    map.emplace(2, 20);

    EXPECT_DEATH([[maybe_unused]] auto res = map.emplace(3, 30), "flat_map capacity exceeded");
}
#endif

TEST(flat_map, object_lifetime)
{
    lifecycle_tracker::reset();

    {
        gut::flat_map<std::string, lifecycle_tracker, 5> map;

        map.emplace("c", 3);
        map.emplace("a", 1);
        map.emplace("e", 5);
        map.emplace("b", 2);
        map.emplace("d", 4);

        EXPECT_EQ(lifecycle_tracker::alive_count, 5);

        map.erase(map.find("b"));
        EXPECT_EQ(lifecycle_tracker::alive_count, 4);

        map.erase(map.begin());
        EXPECT_EQ(lifecycle_tracker::alive_count, 3);

        map.clear();
        EXPECT_EQ(lifecycle_tracker::alive_count, 0);

        map.emplace("x", 10);
        map.emplace("y", 20);
        EXPECT_EQ(lifecycle_tracker::alive_count, 2);
    }

    EXPECT_EQ(lifecycle_tracker::alive_count, 0);
    EXPECT_EQ(lifecycle_tracker::construct_count, lifecycle_tracker::destruct_count);
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
