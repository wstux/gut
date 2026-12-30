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

#ifndef _LIBS_GUT_DETAILS_UTILS_FLAT_SET_H_
#define _LIBS_GUT_DETAILS_UTILS_FLAT_SET_H_

#include <cassert>
#include <cstring>
#include <algorithm>
#include <memory_resource>

namespace wstux {
namespace gut {
namespace details {

/**
 *  \brief  Cache-friendly, deduplicated sorted set backed by a std::pmr::vector
 *      with amortized O(1) front erasure.
 *  \tparam T - trivially copyable element type (e.g., fixed-size std::array<char, N>).
 *  \tparam TCompare - strict weak ordering comparator (defaults to std::less<T>).
 *
 *  \details    Designed for producer-consumer queues where filenames arrive nearly in
 *      chronological order and are always consumed from the front (smallest key first).
 *      Instead of paying per-node heap allocations and pointer-chasing overhead of
 *      std::pmr::set, all elements are stored contiguously in a single PMR buffer.
 *
 *      Sliding-window buffer layout:
 *      \code
 *      vector: [ consumed (0 .. m_head-1) | active sorted elements (m_head .. size-1) | spare capacity ]
 *                                         ^                                          ^
 *                                       begin()                                    end()
 *      \endcode
 *
 *      Complexity & memory characteristics:
 *      - Front removal: O(1) cursor advance. Once the consumed prefix reaches at
 *        least compact threshold elements (~4 KiB) and occupies 50% of the vector,
 *        remaining elements are compacted to offset 0 via a single std::memmove.
 *        When fully drained, the vector is cleared in place while retaining its
 *        allocated capacity.
 *      - Chronological insertion: O(1) amortized push_back fast path when val > back().
 *        Out-of-order arrivals fall back to std::lower_bound + contiguous insert within
 *        [begin(), end()).
 *      - Batch reload: O(K log K) bulk load for directory scans without per-element
 *        binary searches.
 *
 *  \warning    Not thread-safe. External synchronization is required for concurrent access.
 */
template<typename T, typename TCompare = std::less<T>>
class flat_set final : private TCompare
{
private:
    static_assert(std::is_trivially_copyable_v<T>, "flat_set requires trivially copyable elements");

public:
    using value_type = T;
    using size_type = std::size_t;
    using const_iterator = typename std::pmr::vector<T>::const_iterator;

private:
    /// \brief  Minimum number of consumed front slots before triggering compact().
    /// \details    Prevents redundant std::memmove calls during steady-state 1-in/1-out
    ///     streaming when only a few elements reside in the buffer. 4096 is a byte
    ///     budget (~4 KiB, one memory page)
    static constexpr size_type k_compact_threshold = std::max<size_type>(64, 4096 / sizeof(T));

public:
    /// \brief  Constructs an empty flat_set backed by resource.
    /// \param  p_res - non-null std::pmr::memory_resource used for vector storage.
    /// \param  comp - comparator instance.
    explicit flat_set(std::pmr::memory_resource* p_res, const TCompare& comp = TCompare())
        : TCompare(comp)
        , m_vec(p_res)
    {
        assert(p_res != nullptr && "flat_set requires a non-null memory_resource");
    }

    flat_set(const flat_set&) = delete;
    flat_set& operator=(const flat_set&) = delete;
    flat_set(flat_set&&) = delete;
    flat_set& operator=(flat_set&&) = delete;

    /// \brief  Returns a const iterator to the smallest active element.
    /// \return A const iterator to the smallest active element.
    [[nodiscard]] const_iterator begin() const noexcept { return m_vec.begin() + static_cast<std::ptrdiff_t>(m_head); }

    /// \brief  Returns the number of elements that can be held without reallocating.
    /// \return The number of elements that can be held without reallocating.
    [[nodiscard]] size_type capacity() const noexcept { return m_vec.capacity(); }

    /// \brief  Clears all elements while preserving allocated vector capacity.
    void clear() noexcept
    {
        m_vec.clear();
        m_head = 0;
    }

    /// \brief  Inserts value into the set if an equivalent element does not already exist.
    /// \param  val - value to insert.
    /// \return true if value was inserted; false if it was a duplicate.
    bool emplace(const T& val)
    {
        const TCompare& comp = static_cast<const TCompare&>(*this);

        // Fast path: strictly ascending chronological arrival
        if (empty() || comp(m_vec.back(), val)) {
            if (m_head > 0 && m_vec.size() == m_vec.capacity()) {
                compact();
            }
            m_vec.push_back(val);
            return true;
        }

        // Duplicate check against the tail element
        if (! comp(val, m_vec.back())) {
            return false;
        }

        // Out-of-order arrival: binary search within active window [begin(), end())
        const const_iterator first = begin();
        const const_iterator last = end();
        const const_iterator it = std::lower_bound(first, last, val, comp);
        if (it != last && ! comp(val, *it)) {
            return false;
        }

        if (m_head > 0 && m_vec.size() == m_vec.capacity()) {
            const std::ptrdiff_t offset = it - first;
            compact();
            m_vec.insert(begin() + offset, val);
        } else {
            m_vec.insert(it, val);
        }
        return true;
    }

    /// \brief  Checks whether the active window contains no elements.
    /// \return true if container is empty; false otherwise.
    [[nodiscard]] bool empty() const noexcept { return m_head == m_vec.size(); }

    /// \brief  Returns a const iterator one past the largest active element.
    /// \return A const iterator one past the largest active element.
    [[nodiscard]] const_iterator end() const noexcept { return m_vec.end(); }

    /// \brief  Compatibility wrapper for std::set::erase(begin()); only front erasure is supported.
    void erase([[maybe_unused]] const_iterator it) noexcept
    {
        assert(it == begin() && "Only front element erase is supported");
        pop();
    }

    /// \brief  Returns a const reference to the smallest active element (must not be empty).
    /// \return A const reference to the smallest active element.
    [[nodiscard]] const T& front() const noexcept { assert(! empty()); return m_vec[m_head]; }

    /// \brief  Removes the smallest active element in amortized O(1) time.
    void pop() noexcept
    {
        if (empty()) {
            return;
        }
        ++m_head;
        if (m_head == m_vec.size()) {
            m_vec.clear();
            m_head = 0;
        } else if (m_head >= k_compact_threshold && m_head * 2 >= m_vec.size()) {
            compact();
        }
    }

    /// \brief  Appends value without sorting or deduplication.
    /// \warning    Must be followed by sort_and_dedup().
    void push_unsorted(const T& val)
    {
        if (m_head > 0 && m_vec.size() == m_vec.capacity()) {
            compact();
        }
        m_vec.push_back(val);
    }

    /// \brief  Pre-allocates storage for at least cap elements in the underlying PMR resource.
    /// \param  cap - required number of elements.
    void reserve(size_type cap) { m_vec.reserve(cap); }

    /// \brief  Returns the number of active elements in the set.
    /// \return The number of active elements in the set.
    [[nodiscard]] size_type size() const noexcept { return m_vec.size() - m_head; }

    /// \brief  Sorts and removes duplicates within the active window `[begin(), end())`.
    void sort_and_dedup()
    {
        if (size() <= 1) {
            return;
        }

        const TCompare& comp = static_cast<const TCompare&>(*this);
        const typename std::pmr::vector<T>::iterator first = m_vec.begin() + static_cast<std::ptrdiff_t>(m_head);
        const typename std::pmr::vector<T>::iterator last = m_vec.end();
        std::sort(first, last, comp);
        const typename std::pmr::vector<T>::iterator unique_end = std::unique(first, last,
            [&comp](const T& a, const T& b) noexcept { return ! comp(a, b) && ! comp(b, a); });
        m_vec.erase(unique_end, last);
    }

private:
    /// \brief  Shifts active elements [m_head, size) back to index 0 via std::memmove.
    void compact() noexcept
    {
        const size_type remaining = m_vec.size() - m_head;
        if (remaining > 0) {
            std::memmove(m_vec.data(), m_vec.data() + m_head, remaining * sizeof(T));
        }
        m_vec.resize(remaining);
        m_head = 0;
    }

private:
    std::pmr::vector<T> m_vec;
    size_type m_head = 0;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_FLAT_SET_H_ */
