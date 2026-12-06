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

static thread_local size_t g_alloc_count = 0;
static thread_local size_t g_alloc_bytes = 0;

void* operator new(size_t size)
{
    ++g_alloc_count;
    g_alloc_bytes += size;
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

class memory_manager : public benchmark::MemoryManager
{
public:
    void Start() override
    {
        g_alloc_count = 0;
        g_alloc_bytes = 0;
    }

    void Stop(Result& result) override
    {
        result.num_allocs = g_alloc_count;
        result.max_bytes_used = g_alloc_bytes;
    }
};

namespace {

namespace gut = ::wstux::gut;
namespace details = gut::details;
namespace fq = gut::details::fq;

class filequeue_tail_fixture : public benchmark::Fixture
{
public:
    void SetUp(const ::benchmark::State&) override
    {
        m_root_dir = make_tmp_dir("perf_filequeue_tail_fixture");
        std::filesystem::create_directory(m_root_dir);
    }

    void TearDown(const ::benchmark::State&) override
    {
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

    std::shared_ptr<fq::tail> make_tail(const std::filesystem::path& nook_dir,
                                        std::shared_ptr<details::directory>& p_dir, fq::cleaner::ptr& p_cleaner)
    {
        p_dir = std::make_shared<details::directory>(nook_dir.string());
        if (! p_dir->open()) {
            return nullptr;
        }
        p_cleaner = std::make_shared<fq::cleaner>([]() -> bool { return false; });
        std::shared_ptr<fq::tail> p_tail = std::make_shared<fq::tail>(*p_dir, p_cleaner, m_p_logging_handler, []() -> bool { return false; });
        if (! p_tail->start()) {
            return nullptr;
        }
        return p_tail;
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
        std::filesystem::remove_all(nook_dir);
        std::filesystem::create_directories(nook_dir);
        populate_files(nook_dir, primary_cnt, active_cnt, files_cnt);

        std::shared_ptr<details::directory> p_nook_dir;
        fq::cleaner::ptr p_cleaner;
        std::shared_ptr<fq::tail> p_tail = make_tail(nook_dir, p_nook_dir, p_cleaner);
        if (! p_tail) {
            state.SkipWithError("Filed to create tail");
            break;
        }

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
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(g_alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(g_alloc_bytes), benchmark::Counter::kAvgIterations);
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
        std::filesystem::remove_all(nook_dir);
        std::filesystem::create_directories(nook_dir);
        populate_files(nook_dir, primary_cnt, active_cnt, files_cnt);

        std::shared_ptr<details::directory> p_nook_dir;
        fq::cleaner::ptr p_cleaner;
        std::shared_ptr<fq::tail> p_tail = make_tail(nook_dir, p_nook_dir, p_cleaner);
        if (! p_tail) {
            state.SkipWithError("Filed to create tail");
            break;
        }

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
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(g_alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(g_alloc_bytes), benchmark::Counter::kAvgIterations);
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
        std::filesystem::remove_all(nook_dir);
        std::filesystem::create_directories(nook_dir);
        populate_files(nook_dir, primary_cnt, active_cnt, files_cnt);

        std::shared_ptr<details::directory> p_nook_dir;
        fq::cleaner::ptr p_cleaner;
        std::shared_ptr<fq::tail> p_tail = make_tail(nook_dir, p_nook_dir, p_cleaner);
        if (! p_tail) {
            state.SkipWithError("Filed to create tail");
            break;
        }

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
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(g_alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(g_alloc_bytes), benchmark::Counter::kAvgIterations);
}

BENCHMARK_DEFINE_F(filequeue_tail_fixture, inotify)(benchmark::State& state)
{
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

    std::shared_ptr<details::directory> p_nook_dir;
    fq::cleaner::ptr p_cleaner;
    std::shared_ptr<fq::tail> p_tail = make_tail(nook_dir, p_nook_dir, p_cleaner);
    if (! p_tail) {
        state.SkipWithError("Filed to create tail");
    }

    std::string filename;
    details::tmp_dir::ptr p_dir_out;
    for (auto _ : state) {
        state.PauseTiming();
        for (size_t i = 0; i < batch_size; ++i) {
            const std::string name = generate_file_name();
            std::filesystem::path tmp_file = stage_dir / name;
            int fd = ::open(tmp_file.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
            if (fd >= 0) {
                ::close(fd);
            }
            std::filesystem::rename(tmp_file, active_dir / name);
        }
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
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(g_alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(g_alloc_bytes), benchmark::Counter::kAvgIterations);
}

} // namespace

BENCHMARK_REGISTER_F(filequeue_tail_fixture, reading_all_in_one)->Unit(benchmark::kMillisecond);

BENCHMARK_REGISTER_F(filequeue_tail_fixture, reading_kway_merge)->Unit(benchmark::kMillisecond);

BENCHMARK_REGISTER_F(filequeue_tail_fixture, reading_sliding_window)->Unit(benchmark::kMillisecond);

BENCHMARK_REGISTER_F(filequeue_tail_fixture, inotify)->Arg(10)->Arg(100)->Arg(1000)->Unit(benchmark::kMicrosecond);

int main(int argc, char** argv)
{
    memory_manager mm;
    benchmark::RegisterMemoryManager(&mm);
    benchmark::Initialize(&argc, argv);
    benchmark::RunSpecifiedBenchmarks();
    benchmark::RegisterMemoryManager(nullptr);
    return 0;
}
