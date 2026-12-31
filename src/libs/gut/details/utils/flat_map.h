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

#ifndef _LIBS_GUT_DETAILS_UTILS_FLAT_MAP_H_
#define _LIBS_GUT_DETAILS_UTILS_FLAT_MAP_H_

#include <cstddef>
#include <array>
#include <new>
#include <tuple>

namespace wstux {
namespace gut {
namespace details {

/**
 *  \brief  Fixed-capacity, stack-allocated sorted associative container.
 *  \tparam TKey - key type (must support operator< and operator==).
 *  \tparam TValue - mapped value type (must be move-assignable and nothrow-destructible).
 *  \tparam N - compile-time maximum number of elements (must be greater than 0).
 *
 *  \details    Stores up to N key-value pairs sorted in ascending key order inside
 *      an inline, properly aligned buffer without any dynamic heap allocations.
 *
 *      Memory layout:
 *      \code
 *      storage: [ slot 0 | slot 1 | ... | slot m_size-1 | uninitialized ... N-1 ]
 *               ^                                       ^
 *             begin()                                 end()
 *      \endcode
 *
 *      Complexity characteristics:
 *      - Lookup (find): O(N) linear scan with early exit on sorted keys (optimal
 *        for small capacities such as N <= 16 where contiguous L1 cache traversal
 *        outperforms binary search branch mispredictions).
 *      - Insertion (emplace): O(N) element shift in contiguous memory; triggers an
 *        assertion and returns {end(), false} if full().
 *      - Erasure (erase): O(N) element shift; invalidates iterators at or after pos.
 *
 *  \note   Requires value_type to be nothrow-move-constructible, nothrow-move-assignable,
 *      and nothrow-destructible. Key comparisons (< and ==) must not throw.
 *
 *  \warning    Not thread-safe. External synchronization is required for concurrent access.
 */
template<typename TKey, typename TValue, std::size_t N>
class flat_map final
{
    static_assert(N > 0, "flat_map capacity must be greater than zero");

public:
    using key_type = TKey;
    using mapped_type = TValue;
    using value_type = std::pair<TKey, TValue>;
    using size_type = std::size_t;
    using iterator = value_type*;
    using const_iterator = const value_type*;

    static_assert(std::is_nothrow_move_constructible_v<value_type>, "flat_map value_type must be nothrow-move-constructible");
    static_assert(std::is_nothrow_move_assignable_v<value_type>, "flat_map value_type must be nothrow-move-assignable");
    static_assert(std::is_nothrow_destructible_v<value_type>, "flat_map value_type must be nothrow-destructible");

public:
    /// \brief  Constructs an empty map with zero active elements.
    flat_map() noexcept = default;

    /// \brief  Destroys all active elements and releases the inline storage.
    ~flat_map() noexcept { clear(); }

    flat_map(const flat_map&) = delete;
    flat_map& operator=(const flat_map&) = delete;
    flat_map(flat_map&&) = delete;
    flat_map& operator=(flat_map&&) = delete;

    /// \brief  Returns an iterator to the first element.
    /// \return An iterator to the first element.
    [[nodiscard]] iterator begin() noexcept { return std::launder(reinterpret_cast<value_type*>(m_storage.data())); }

    /// \brief  Returns a const iterator to the first element.
    /// \return A const iterator to the first element.
    [[nodiscard]] const_iterator begin() const noexcept { return std::launder(reinterpret_cast<const value_type*>(m_storage.data())); }

    /// \brief  Returns an iterator one past the last active element.
    /// \return An iterator one past the last active element.
    [[nodiscard]] iterator end() noexcept { return begin() + m_size; }

    /// \brief  Returns a const iterator one past the last active element.
    /// \return A const iterator one past the last active element.
    [[nodiscard]] const_iterator end() const noexcept { return begin() + m_size; }

    /// \brief  Returns a const iterator to the first element.
    /// \return A const iterator to the first element.
    [[nodiscard]] const_iterator cbegin() const noexcept { return begin(); }

    /// \brief  Returns a const iterator one past the last active element.
    /// \return A const iterator one past the last active element.
    [[nodiscard]] const_iterator cend() const noexcept { return end(); }

    /// \brief  Destroys all active elements in place and resets size to zero.
    void clear() noexcept
    {
        if constexpr (! std::is_trivially_destructible_v<value_type>) {
            for (size_type i = 0; i < m_size; ++i) {
                ptr(i)->~value_type();
            }
        }
        m_size = 0;
    }

    /// \brief  Returns the compile-time maximum number of elements.
    /// \return The maximum number of elements.
    [[nodiscard]] constexpr size_type capacity() const noexcept { return N; }

    /// \brief  Checks whether the container has no active elements.
    /// \return true if container is empty; otherwise false.
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }

    /// \brief  Constructs a new element in place if its key does not already exist.
    /// \param  key - key to look up or insert.
    /// \param  args - arguments forwarded to construct the mapped value.
    /// \return A pair consisting of an iterator to the inserted/existing element and
    ///     a boolean indicating whether insertion took place. Returns {end(), false}
    ///     if the container is already full.
    template<typename K, typename... TArgs>
    std::pair<iterator, bool> emplace(K&& key, TArgs&&... args)
    {
        size_type pos = 0;
        while (pos < m_size && ptr(pos)->first < key) {
            ++pos;
        }

        if (pos < m_size && ptr(pos)->first == key) {
            return {ptr(pos), false};
        }

        assert(! full() && "flat_map capacity exceeded");
        if (full()) {
            return {end(), false};
        }

        for (size_type i = m_size; i > pos; --i) {
            value_type* dst = ptr(i);
            value_type* src = ptr(i - 1);
            if (i == m_size) {
                ::new (static_cast<void*>(dst)) value_type(std::move(*src));
            } else {
                *dst = std::move(*src);
            }
        }

        value_type* target = ptr(pos);
        if (pos < m_size) {
            target->~value_type();
        }
        ::new (static_cast<void*>(target)) value_type(std::piecewise_construct,
            std::forward_as_tuple(std::forward<K>(key)),
            std::forward_as_tuple(std::forward<TArgs>(args)...));

        ++m_size;
        return {target, true};
    }

    /// \brief  Removes the element at pos and shifts subsequent elements left.
    /// \param  pos - valid iterator pointing to an active element.
    /// \return Iterator following the removed element (or end if the last element was erased).
    iterator erase(const_iterator pos) noexcept
    {
        assert(pos >= cbegin() && pos < cend() && "Invalid iterator passed to flat_map::erase");
        const size_type idx = static_cast<size_type>(pos - cbegin());

        for (size_type i = idx; i + 1 < m_size; ++i) {
            *ptr(i) = std::move(*ptr(i + 1));
        }

        --m_size;
        ptr(m_size)->~value_type();

        return begin() + idx;
    }

    /// \brief  Finds an element with key equivalent to key.
    /// \return Iterator to the matching element, or end if not found.
    template<typename K>
    [[nodiscard]] iterator find(const K& key) noexcept
    {
        for (size_type i = 0; i < m_size; ++i) {
            value_type* p = ptr(i);
            if (p->first == key) {
                return p;
            }
            if (key < p->first) {
                break;
            }
        }
        return end();
    }

    /// \brief  Finds an element with key equivalent to key.
    /// \return Const iterator to the matching element, or end if not found.
    template<typename K>
    [[nodiscard]] const_iterator find(const K& key) const noexcept
    {
        for (size_type i = 0; i < m_size; ++i) {
            const value_type* p = ptr(i);
            if (p->first == key) {
                return p;
            }
            if (key < p->first) {
                break;
            }
        }
        return end();
    }

    /// \brief  Checks whether the container has reached its compile-time capacity N.
    /// \return true if container is fill; otherwise false.
    [[nodiscard]] bool full() const noexcept { return m_size == N; }

    /// \brief  Returns the number of currently active elements.
    /// \return The number of currently active elements.
    [[nodiscard]] size_type size() const noexcept { return m_size; }

private:
    /// \brief  Returns a laundered pointer to the live element in slot i.
    /// \return A pointer to the element.
    value_type* ptr(size_type i) noexcept
    {
        assert(i < N);
        return std::launder(reinterpret_cast<value_type*>(m_storage[i].data()));
    }

    /// \brief  Returns a laundered const pointer to the live element in slot i.
    /// \return A const pointer to the element.
    const value_type* ptr(size_type i) const noexcept
    {
        assert(i < N);
        return std::launder(reinterpret_cast<const value_type*>(m_storage[i].data()));
    }

private:
    alignas(value_type) std::array<std::array<std::byte, sizeof(value_type)>, N> m_storage;
    size_type m_size = 0;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_FLAT_MAP_H_ */
