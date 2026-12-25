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

//#include <cassert>
#include <cstddef>
#include <array>
#include <new>
#include <tuple>
//#include <utility>

namespace wstux {
namespace gut {
namespace details {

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

public:
    flat_map() noexcept = default;

    ~flat_map() noexcept { clear(); }

    flat_map(const flat_map&) = delete;
    flat_map& operator=(const flat_map&) = delete;
    flat_map(flat_map&&) = delete;
    flat_map& operator=(flat_map&&) = delete;

    [[nodiscard]] iterator begin() noexcept { return std::launder(reinterpret_cast<value_type*>(m_storage.data()));; }
    [[nodiscard]] const_iterator begin() const noexcept { return std::launder(reinterpret_cast<const value_type*>(m_storage.data())); }
    [[nodiscard]] const_iterator cbegin() const noexcept { return std::launder(reinterpret_cast<const value_type*>(m_storage.data())); }

    [[nodiscard]] iterator end() noexcept { return begin() + m_size; }
    [[nodiscard]] const_iterator end() const noexcept { return begin() + m_size; }
    [[nodiscard]] const_iterator cend() const noexcept { return begin() + m_size; }

    [[nodiscard]] constexpr size_type capacity() const noexcept { return N; }

    void clear() noexcept
    {
        if constexpr (! std::is_trivially_destructible_v<value_type>) {
            for (size_type i = 0; i < m_size; ++i) {
                ptr(i)->~value_type();
            }
        }
        m_size = 0;
    }

    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }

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

        assert(! full() && "static_flat_map capacity exceeded");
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
        if (pos == m_size) {
            ::new (static_cast<void*>(target)) value_type(std::piecewise_construct,
                std::forward_as_tuple(std::forward<K>(key)),
                std::forward_as_tuple(std::forward<TArgs>(args)...));
        } else {
            target->~value_type();
            ::new (static_cast<void*>(target)) value_type(std::piecewise_construct,
                std::forward_as_tuple(std::forward<K>(key)),
                std::forward_as_tuple(std::forward<TArgs>(args)...));
        }

        ++m_size;
        return {target, true};
    }

    iterator erase(const iterator pos) noexcept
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

    [[nodiscard]] bool full() const noexcept { return m_size == N; }

    [[nodiscard]] size_type size() const noexcept { return m_size; }

private:
    value_type* ptr(size_type i) noexcept { return std::launder(reinterpret_cast<value_type*>(m_storage[i].data())); }
    const value_type* ptr(size_type i) const noexcept { return std::launder(reinterpret_cast<const value_type*>(m_storage[i].data())); }

private:
    alignas(value_type) std::array<std::array<std::byte, sizeof(value_type)>, N> m_storage;
    size_type m_size = 0;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_FLAT_MAP_H_ */
