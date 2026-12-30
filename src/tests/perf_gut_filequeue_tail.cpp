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
#include <sys/file.h>

#include <cstdlib>
#include <filesystem>
#include <new>
#include <random>
#include <string>

#include <benchmark/benchmark.h>

#include "gut/logging_handler.h"
#include "gut/details/constants.h"
#include "gut/details/filequeue/cleaner.h"
#include "gut/details/filequeue/tail.h"
#include "gut/details/utils/generator.h"
#include "gut/details/utils/tmp_dir.h"

struct alloc_stats final
{
    void account(size_t size)
    {
        if (enabled) {
            ++alloc_count;
            alloc_bytes += size;
        }
    }

    void reset(bool is_enabled = false)
    {
        alloc_count = 0;
        alloc_bytes = 0;
        enabled = is_enabled;
    }

    size_t alloc_count = 0;
    size_t alloc_bytes = 0;
    bool enabled = false;
};

static thread_local alloc_stats tl_stats;

#if defined(PERF_GUT_ALLOC_CHECK)

void* operator new(size_t size)
{
    tl_stats.account(size);
    if (void* p = std::malloc(size)) {
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

    #if __cpp_aligned_new >= 201606L

    void* operator new(size_t size, std::align_val_t al)
    {
        tl_stats.account(size);
        size_t padded_size = (size + static_cast<size_t>(al) - 1) & ~(static_cast<size_t>(al) - 1);
        if (void* p = std::aligned_alloc(static_cast<size_t>(al), padded_size)) {
            return p;
        }
        throw std::bad_alloc();
    }

    void* operator new[](size_t size, std::align_val_t al) { return ::operator new(size, al); }
    void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
    void operator delete(void* p, size_t, std::align_val_t) noexcept { std::free(p); }
    void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
    void operator delete[](void* p, size_t, std::align_val_t) noexcept { std::free(p); }

    #endif
#endif

namespace {

namespace gut = ::wstux::gut;
namespace details = gut::details;
namespace fq = gut::details::fq;

class filequeue_tail_fixture : public benchmark::Fixture
{
public:
    struct tail_ctx final
    {
        using ptr = std::shared_ptr<tail_ctx>;

        std::shared_ptr<details::directory> p_nook_dir;
        std::shared_ptr<fq::cleaner> p_cleaner;
        std::shared_ptr<fq::tail> p_tail;
    };

public:
    void SetUp(const ::benchmark::State&) override
    {
        m_root_dir = make_tmp_dir("perf_filequeue_tail_fixture");
        std::filesystem::create_directory(m_root_dir);

        tl_stats.reset(true);
    }

    void TearDown(const ::benchmark::State&) override
    {
        tl_stats.enabled = false;
        std::filesystem::remove_all(m_root_dir);
    }

    static std::string generate_dir_name()
    {
        char name[details::gk_name_buffer_size];
        details::generate_name(name, details::gk_name_length);
        return std::string(name);
    }

    static std::string generate_file_name()
    {
        char name[details::gk_name_buffer_size];
        details::generate_name(name, details::gk_name_length);
        return (std::string(name) + ".dat");
    }

    tail_ctx::ptr make_tail(const std::filesystem::path& nook_dir)
    {
        tail_ctx::ptr p_ctx = std::make_shared<tail_ctx>();
        p_ctx->p_nook_dir = std::make_shared<details::directory>(nook_dir.string(), std::pmr::get_default_resource());
        if (! p_ctx->p_nook_dir->open()) {
            return nullptr;
        }
        p_ctx->p_cleaner = std::make_shared<fq::cleaner>(m_dir_pool, std::pmr::get_default_resource(), []() -> bool { return false; });
        p_ctx->p_tail =
            std::make_shared<fq::tail>(*(p_ctx->p_nook_dir), *(p_ctx->p_cleaner), m_dir_pool, std::pmr::get_default_resource(),
                                       m_p_logging_handler, []() -> bool { return false; });
        if (! p_ctx->p_tail->start()) {
            return nullptr;
        }
        return p_ctx;
    }

    void populate_files(const std::filesystem::path& nook_dir, const size_t primary_count,
                        const size_t active_per_primary, const size_t files_per_active)
    {
        for (size_t i = 0; i < primary_count; ++i) {
            std::filesystem::path primary_dir = nook_dir / generate_dir_name();
            std::filesystem::create_directory(primary_dir);

            for (size_t j = 0; j < active_per_primary; ++j) {
                std::filesystem::path active_dir = primary_dir / generate_dir_name();
                std::filesystem::create_directory(active_dir);

                for (size_t k = 0; k < files_per_active; ++k) {
                    std::filesystem::path file_path = active_dir / generate_file_name();
                    int fd = ::open(file_path.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
                    if (fd >= 0) {
                        ::close(fd);
                    }
                }
            }
        }
    }

    const std::filesystem::path& root_dir() const { return m_root_dir; }

private:
    static std::filesystem::path make_tmp_dir(const std::string& prefix)
    {
        std::filesystem::path temp_dir = std::filesystem::temp_directory_path();

        std::random_device rd;
        std::mt19937 prng(rd());
        std::uniform_int_distribution<uint32_t> rand_dist;

        std::string rand_hex = std::to_string(rand_dist(prng));
        std::filesystem::path dir = temp_dir / (prefix + "_" + rand_hex);
        if (! std::filesystem::create_directories(dir)) {
            return "";
        }
        return dir;
    }

private:
    std::filesystem::path m_root_dir;
    gut::logging_handler::ptr m_p_logging_handler;
    std::pmr::synchronized_pool_resource m_dir_pool{std::pmr::pool_options{256, sizeof(details::tmp_dir)}};
};

BENCHMARK_DEFINE_F(filequeue_tail_fixture, reading_all_in_one)(benchmark::State& state)
{
    const size_t primary_cnt = 1;
    const size_t active_cnt  = 1;
    const size_t files_cnt   = 1000;
    const size_t total_files = primary_cnt * active_cnt * files_cnt;

    const std::filesystem::path nook_dir = root_dir() / "merge_and_rotation_all_in_one";
    for (auto _ : state) {
        state.PauseTiming();
        tl_stats.enabled = false;
        std::filesystem::remove_all(nook_dir);
        std::filesystem::create_directories(nook_dir);
        populate_files(nook_dir, primary_cnt, active_cnt, files_cnt);

        tail_ctx::ptr p_ctx = make_tail(nook_dir);
        if (! p_ctx) {
            state.SkipWithError("Filed to create tail");
            break;
        }
        std::shared_ptr<fq::tail> p_tail = p_ctx->p_tail;

        tl_stats.enabled = true;
        state.ResumeTiming();

        std::string filename;
        details::tmp_dir::ptr p_dir;
        size_t consumed = 0;
        while (p_tail->get(filename, p_dir, 0)) {
            benchmark::DoNotOptimize(filename);
            ++consumed;
        }
        if (consumed != total_files) {
            state.SkipWithError("Mismatch in consumed files count");
            break;
        }
    }

    state.SetItemsProcessed(state.iterations() * total_files);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(filequeue_tail_fixture, reading_kway_merge)(benchmark::State& state)
{
    const size_t primary_cnt = 2;
    const size_t active_cnt  = 8;
    const size_t files_cnt   = 500;
    const size_t total_files = primary_cnt * active_cnt * files_cnt;

    const std::filesystem::path nook_dir = root_dir() / "merge_and_rotation_kway_merge";
    for (auto _ : state) {
        state.PauseTiming();
        tl_stats.enabled = false;
        std::filesystem::remove_all(nook_dir);
        std::filesystem::create_directories(nook_dir);
        populate_files(nook_dir, primary_cnt, active_cnt, files_cnt);

        tail_ctx::ptr p_ctx = make_tail(nook_dir);
        if (! p_ctx) {
            state.SkipWithError("Filed to create tail");
            break;
        }
        std::shared_ptr<fq::tail> p_tail = p_ctx->p_tail;

        tl_stats.enabled = true;
        state.ResumeTiming();

        std::string filename;
        details::tmp_dir::ptr p_dir;
        size_t consumed = 0;
        while (p_tail->get(filename, p_dir, 0)) {
            benchmark::DoNotOptimize(filename);
            ++consumed;
        }
        if (consumed != total_files) {
            state.SkipWithError("Mismatch in consumed files count");
            break;
        }
    }

    state.SetItemsProcessed(state.iterations() * total_files);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(filequeue_tail_fixture, reading_sliding_window)(benchmark::State& state)
{
    const size_t primary_cnt = 2;
    const size_t active_cnt  = 8;
    const size_t files_cnt   = 500;
    const size_t total_files = primary_cnt * active_cnt * files_cnt;

    const std::filesystem::path nook_dir = root_dir() / "merge_and_rotation_sliding_window";
    for (auto _ : state) {
        state.PauseTiming();
        tl_stats.enabled = false;
        std::filesystem::remove_all(nook_dir);
        std::filesystem::create_directories(nook_dir);
        populate_files(nook_dir, primary_cnt, active_cnt, files_cnt);

        tail_ctx::ptr p_ctx = make_tail(nook_dir);
        if (! p_ctx) {
            state.SkipWithError("Filed to create tail");
            break;
        }
        std::shared_ptr<fq::tail> p_tail = p_ctx->p_tail;

        tl_stats.enabled = true;
        state.ResumeTiming();

        std::string filename;
        details::tmp_dir::ptr p_dir;
        size_t consumed = 0;
        while (p_tail->get(filename, p_dir, 0)) {
            benchmark::DoNotOptimize(filename);
            ++consumed;
        }
        if (consumed != total_files) {
            state.SkipWithError("Mismatch in consumed files count");
            break;
        }
    }

    state.SetItemsProcessed(state.iterations() * total_files);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(filequeue_tail_fixture, inotify)(benchmark::State& state)
{
    tl_stats.enabled = false;
    const size_t batch_size = state.range(0);

    const std::filesystem::path nook_dir = root_dir() / "inotify";
    std::filesystem::path primary_dir = nook_dir / generate_dir_name();
    std::filesystem::path active_dir = primary_dir / generate_dir_name();
    std::filesystem::path stage_dir = root_dir() / "staging_tmp";
    std::filesystem::create_directories(active_dir);
    std::filesystem::create_directories(stage_dir);

    int writer_dir_fd = ::open(active_dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (writer_dir_fd < 0 || ::flock(writer_dir_fd, LOCK_SH | LOCK_NB) != 0) {
        if (writer_dir_fd >= 0) {
            ::close(writer_dir_fd);
        }
        state.SkipWithError("Failed to lock active_dir");
    }

    tail_ctx::ptr p_ctx = make_tail(nook_dir);
    if (! p_ctx) {
        state.SkipWithError("Filed to create tail");
    }
    std::shared_ptr<fq::tail> p_tail = p_ctx->p_tail;

    std::string filename;
    details::tmp_dir::ptr p_dir_out;
    for (auto _ : state) {
        state.PauseTiming();
        tl_stats.enabled = false;
        for (size_t i = 0; i < batch_size; ++i) {
            const std::string name = generate_file_name();
            std::filesystem::path tmp_file = stage_dir / name;
            int fd = ::open(tmp_file.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
            if (fd >= 0) {
                ::close(fd);
            }
            std::filesystem::rename(tmp_file, active_dir / name);
        }
        tl_stats.enabled = true;
        state.ResumeTiming();

        size_t read_count = 0;
        while (read_count < batch_size && p_tail->get(filename, p_dir_out, 100)) {
            benchmark::DoNotOptimize(filename);
            ++read_count;
        }
        if (read_count != batch_size) {
            state.SkipWithError("Lost inotify events");
            break;
        }
    }

    ::close(writer_dir_fd);
    state.SetItemsProcessed(state.iterations() * batch_size);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

} // namespace

BENCHMARK_REGISTER_F(filequeue_tail_fixture, reading_all_in_one)->Unit(benchmark::kMillisecond);

BENCHMARK_REGISTER_F(filequeue_tail_fixture, reading_kway_merge)->Unit(benchmark::kMillisecond);

BENCHMARK_REGISTER_F(filequeue_tail_fixture, reading_sliding_window)->Unit(benchmark::kMillisecond);

BENCHMARK_REGISTER_F(filequeue_tail_fixture, inotify)->Arg(10)->Arg(100)->Arg(1000)->Unit(benchmark::kMicrosecond);

BENCHMARK_MAIN();
