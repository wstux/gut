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
#include <filesystem>
#include <functional>
#include <random>
#include <thread>

#include <gtest/gtest.h>

#include "gut/stageitem.h"
#include "gut/stagequeue.h"

namespace {

namespace gut = ::wstux::gut;
namespace details = gut::details;
namespace fq = gut::details::fq;

class stageitem_fixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        m_root_path = make_tmp_dir("ut_gut_stageitem");
        ASSERT_TRUE(std::filesystem::create_directory(m_root_path)) << "Failed to create root directory '" << m_root_path << "'";
    }

    void TearDown() override
    {
        std::filesystem::remove_all(m_root_path);
    }

    const std::filesystem::path& root_path() const { return m_root_path; }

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
};

size_t read(gut::stageitem::ptr& p_item)
{
    size_t value = 0;
    char* ptr = reinterpret_cast<char*>(&value);
    const ssize_t rc = p_item->read(0, ptr, sizeof(size_t));
    if (rc != sizeof(size_t)) {
        return 0;
    }
    return value;
}

bool write(gut::stageitem::ptr& p_item, const size_t value)
{
    const char* ptr = reinterpret_cast<const char*>(&value);
    const ssize_t rc = p_item->write(0, ptr, sizeof(size_t));
    return (rc == sizeof(size_t));
}

} // <anonymous> namespace

TEST_F(stageitem_fixture, read_write)
{
    std::filesystem::path rqueue_dir = root_path() / "iq";
    std::filesystem::path wqueue_dir = root_path() / "create_witem";
    gut::stagequeue::ptr oq = gut::stagequeue::create_queue((root_path() / "oq").string(), []() -> bool { return false; });
    gut::stagequeue::ptr pq = gut::stagequeue::create_queue((root_path() / "pq").string(), oq->path(), []() -> bool { return false; });
    gut::stagequeue::ptr iq = gut::stagequeue::create_queue((root_path() / "iq").string(), pq->path(), []() -> bool { return false; });

    {
        gut::stageitem::ptr p_item = iq->create();
        ASSERT_TRUE(p_item);
        ASSERT_TRUE(write(p_item, 1));
        ASSERT_TRUE(p_item->commit());
    }

    {
        gut::stageitem::ptr p_item = pq->pop(0);
        ASSERT_TRUE(p_item);
        ASSERT_TRUE(read(p_item) == 1);
        ASSERT_TRUE(write(p_item, 2));
        ASSERT_TRUE(p_item->commit());
    }

    {
        gut::stageitem::ptr p_item = oq->pop(0);
        ASSERT_TRUE(p_item);
        ASSERT_TRUE(read(p_item) == 2);
        ASSERT_TRUE(p_item->remove());
    }
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
