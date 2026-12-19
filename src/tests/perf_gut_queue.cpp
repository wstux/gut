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
#include <mutex>
#include <random>
#include <thread>

#include <benchmark/benchmark.h>

#include "gut/stagequeue.h"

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

class queue_fixture : public benchmark::Fixture
{
public:
    void SetUp(const benchmark::State& state) override
    {
        if (state.thread_index() == 0) {
            m_root_dir = make_tmp_dir("perf_queue_fixture");
            m_oq = gut::stagequeue::create_queue((m_root_dir / "output").string(), []() { return false; });
            m_pq = gut::stagequeue::create_queue((m_root_dir / "proc").string(), m_oq->path(), []() { return false; });
            m_iq = gut::stagequeue::create_queue((m_root_dir / "input").string(), m_pq->path(), []() { return false; });
        }
        tl_stats.reset(true);
    }

    void TearDown(const benchmark::State& state) override
    {
        tl_stats.enabled = false;
        if (state.thread_index() == 0) {
            m_oq.reset();
            m_pq.reset();
            m_iq.reset();
            std::error_code ec;
            std::filesystem::remove_all(m_root_dir, ec);
        }
    }

    gut::stagequeue::ptr& input_queue() { return m_iq; }
    gut::stagequeue::ptr& proc_queue() { return m_pq; }
    gut::stagequeue::ptr& output_queue() { return m_oq; }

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
    gut::stagequeue::ptr m_oq;
    gut::stagequeue::ptr m_pq;
    gut::stagequeue::ptr m_iq;
};

BENCHMARK_DEFINE_F(queue_fixture, perf_queue_create)(benchmark::State& state)
{
    gut::stagequeue::ptr& wq = input_queue();
    for (auto _ : state) {
        gut::stageitem::ptr item = wq->create();
        if (! item || ! item->commit()) {
            state.SkipWithError("Failed to create or commit item");
            break;
        }
    }
    state.SetItemsProcessed(state.iterations());
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(queue_fixture, perf_queue_move)(benchmark::State& state)
{
    gut::stagequeue::ptr& iq = input_queue();
    gut::stagequeue::ptr& pq = proc_queue();

    static std::mutex refill_mutex;
    constexpr size_t k_batch_size = 5000;

    size_t processed_count = 0;
    for (auto _ : state) {
        gut::stageitem::ptr item = pq->pop(0);
        if (! item) {
            state.PauseTiming();
            {
                std::lock_guard<std::mutex> lock(refill_mutex);
                item = pq->pop(0);
                if (! item) {
                    for (size_t i = 0; i < k_batch_size; ++i) {
                        if (gut::stageitem::ptr new_item = iq->create()) {
                            new_item->commit();
                        }
                    }
                    item = pq->pop(0);
                }
            }
            state.ResumeTiming();
        }

        if (item && item->commit()) {
            ++processed_count;
        }
    }

    state.SetItemsProcessed(processed_count);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(queue_fixture, perf_queue_process_gut)(benchmark::State& state)
{
    gut::stagequeue::ptr& iq = input_queue();
    gut::stagequeue::ptr& oq = proc_queue();

    size_t processed_count = 0;
    for (auto _ : state) {
        if (gut::stageitem::ptr w_item = iq->create()) {
            if (! w_item->commit()) {
                state.SkipWithError("Failed to create or commit item");
                break;
            }
        }

        if (gut::stageitem::ptr r_item = oq->pop(100)) {
            if (r_item->commit()) {
                ++processed_count;
            }
        }
    }
    state.SetItemsProcessed(processed_count);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(queue_fixture, perf_queue_batch)(benchmark::State& state)
{
    const size_t batch_size = static_cast<size_t>(state.range(0));
    gut::stagequeue::ptr& iq = input_queue();
    gut::stagequeue::ptr& pq = proc_queue();

    for (auto _ : state) {
        for (size_t i = 0; i < batch_size; ++i) {
            gut::stageitem::ptr p_item = iq->create();
            if (! p_item || ! p_item->commit()) {
                state.SkipWithError("Failed to create or commit item in batch");
                break;
            }
        }

        size_t consumed = 0;
        while (consumed < batch_size) {
            gut::stageitem::ptr p_item = pq->pop(100);
            if (! p_item) {
                state.SkipWithError("Unexpected empty pop during batch drain");
                break;
            }
            if (! p_item->commit()) {
                state.SkipWithError("Failed to commit consumed item");
                break;
            }
            ++consumed;
        }
    }

    state.SetItemsProcessed(state.iterations() * batch_size);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/item"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count) / static_cast<double>(batch_size),
                                                       benchmark::Counter::kAvgIterations);
    state.counters["bytes/item"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes) / static_cast<double>(batch_size),
                                                      benchmark::Counter::kAvgIterations);
#endif
}

BENCHMARK_DEFINE_F(queue_fixture, perf_queue_pipeline)(benchmark::State& state)
{
    constexpr size_t k_ops_per_iter = 2500;
    gut::stagequeue::ptr& iq = input_queue();
    gut::stagequeue::ptr& pq = proc_queue();

    size_t local_processed = 0;
    for (auto _ : state) {
        if ((state.thread_index() % 2 == 0)) {
            for (size_t i = 0; i < k_ops_per_iter; ++i) {
                gut::stageitem::ptr p_item = iq->create();
                if (! p_item || ! p_item->commit()) {
                    state.SkipWithError("Producer failed to create/commit item");
                    break;
                }
                ++local_processed;
            }
        } else {
            size_t consumed = 0;
            while (consumed < k_ops_per_iter) {
                if (gut::stageitem::ptr p_item = pq->pop(50)) {
                    if (! p_item->commit()) {
                        state.SkipWithError("Consumer failed to commit item");
                        break;
                    }
                    ++consumed;
                    ++local_processed;
                }
            }
        }
    }

    state.SetItemsProcessed(local_processed);
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif
}

void perf_queue_empty_pop(benchmark::State& state)
{
    std::filesystem::path root_dir = queue_fixture::make_tmp_dir("perf_queue_empty_pop");
    gut::stagequeue::ptr q = gut::stagequeue::create_queue(root_dir.string(), []() { return false; });

    tl_stats.reset(true);
    for (auto _ : state) {
        gut::stageitem::ptr item = q->pop(0);
        benchmark::DoNotOptimize(item);
    }

    state.SetItemsProcessed(state.iterations());
#if defined(PERF_GUT_ALLOC_CHECK)
    state.counters["allocs/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_count), benchmark::Counter::kAvgIterations);
    state.counters["bytes/iter"] = benchmark::Counter(static_cast<double>(tl_stats.alloc_bytes), benchmark::Counter::kAvgIterations);
#endif

    q.reset();
    std::error_code ec;
    std::filesystem::remove_all(root_dir, ec);
}

} // <anonymous> namespace

BENCHMARK_REGISTER_F(queue_fixture, perf_queue_create)->Threads(2)->Threads(4)->Threads(8)->UseRealTime();

BENCHMARK_REGISTER_F(queue_fixture, perf_queue_move)->Threads(1)->Threads(2)->Threads(4)->Threads(8)->UseRealTime();

BENCHMARK_REGISTER_F(queue_fixture, perf_queue_process_gut)->Threads(2)->Threads(4)->Threads(8)->UseRealTime();

//BENCHMARK_REGISTER_F(queue_fixture, perf_queue_batch)->Arg(100)->Arg(2000)->Arg(10000)->MinTime(2.0)->Unit(benchmark::kMillisecond);
//BENCHMARK_REGISTER_F(queue_fixture, perf_queue_batch)->Arg(100)->Arg(2000)->Arg(10000)->Unit(benchmark::kMillisecond);

//BENCHMARK_REGISTER_F(queue_fixture, perf_queue_pipeline)->Threads(2)->Threads(4)->Threads(8)->MinTime(2.0)->Unit(benchmark::kMillisecond);
//BENCHMARK_REGISTER_F(queue_fixture, perf_queue_pipeline)->Threads(2)->Threads(4)->Threads(8)->Unit(benchmark::kMillisecond);

BENCHMARK(perf_queue_empty_pop)->UseRealTime();

BENCHMARK_MAIN();
