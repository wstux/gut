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

#ifndef _LIBS_GUT_DETAILS_UTILS_SORTED_VECTOR_H_
#define _LIBS_GUT_DETAILS_UTILS_SORTED_VECTOR_H_

#include <cstring>
#include <algorithm>
#include <memory_resource>

namespace wstux {
namespace gut {
namespace details {

template<typename T, typename TCompare = std::less<T>>
class pmr_sorted_vector_set final
{
    static_assert(std::is_trivially_copyable_v<T>, "pmr_sorted_vector_set requires trivially copyable key");

public:
    using value_type = T;
    using size_type = std::size_t;
    using const_iterator = typename std::pmr::vector<T>::const_iterator;

public:
    explicit pmr_sorted_vector_set(std::pmr::memory_resource* p_res, const TCompare& comp = TCompare())
        : m_comp(comp)
        , m_vec(p_res)
    {}

    void reserve(size_type cap) { m_vec.reserve(cap); }

    [[nodiscard]] bool empty() const noexcept { return m_head == m_vec.size(); }

    [[nodiscard]] size_type size() const noexcept { return m_vec.size() - m_head; }

    void clear() noexcept
    {
        m_vec.clear();
        m_head = 0;
    }

    [[nodiscard]] const_iterator begin() const noexcept { return m_vec.begin() + m_head; }
    [[nodiscard]] const_iterator end() const noexcept { return m_vec.end(); }

    [[nodiscard]] const T& front() const noexcept
    {
        assert(!empty());
        return m_vec[m_head];
    }

    void pop() noexcept
    {
        if (empty()) {
            return;
        }
        ++m_head;
        if (m_head == m_vec.size()) {
            m_vec.clear();
            m_head = 0;
        } else if (m_head >= 512 && m_head * 2 >= m_vec.size()) {
            compact();
        }
    }

    void erase(const_iterator it) noexcept
    {
        assert(it == begin() && "Only front element erase is supported");
        (void)it;
        pop();
    }

    bool emplace(const T& val)
    {
        // Быстрый путь: строгий хронологический порядок
        if (empty() || m_comp(m_vec.back(), val)) {
            m_vec.push_back(val);
            return true;
        }

        // Проверка дубликата в самом хвосте
        if (!m_comp(val, m_vec.back())) {
            return false;
        }

        // Вставка в активную часть [begin(), end()) при гонке писателей
        auto first = m_vec.begin() + m_head;
        auto last = m_vec.end();
        auto it = std::lower_bound(first, last, val, m_comp);

        if (it != last && !m_comp(val, *it)) {
            return false; // Дубликат
        }

        m_vec.insert(it, val);
        return true;
    }

    // Методы для быстрой пакетной загрузки в reload()
    void push_unsorted(const T& val) { m_vec.push_back(val); }

    void sort_and_dedup()
    {
        auto first = m_vec.begin() + m_head;
        auto last = m_vec.end();
        std::sort(first, last, m_comp);
        auto unique_end = std::unique(first, last, [this](const T& a, const T& b) {
            return !m_comp(a, b) && !m_comp(b, a);
        });
        m_vec.erase(unique_end, last);
    }

private:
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
    TCompare m_comp;
    std::pmr::vector<T> m_vec;
    size_type m_head = 0;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_SORTED_VECTOR_H_ */
