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

#ifndef _LIBS_GUT_DETAILS_UTILS_OBJECT_POOL_H_
#define _LIBS_GUT_DETAILS_UTILS_OBJECT_POOL_H_

#include <cassert>
#include <mutex>
#include <vector>

namespace wstux {
namespace gut {
namespace details {

template<typename T, typename TAllocator = std::allocator<T>>
class object_pool final
{
public:
    explicit object_pool(size_t capacity, const TAllocator& alloc = TAllocator())
        : m_alloc(alloc)
        , m_buffer(capacity, node_allocator(alloc))
    {
        assert(capacity > 0 && "Pool capacity must be greater than zero");

        for (size_t i = 0; i < capacity - 1; ++i) {
            m_buffer[i].p_next = &m_buffer[i + 1];
        }
        m_buffer[capacity - 1].p_next = nullptr;
        m_available_list = &m_buffer[0];
    }

    ~object_pool() { assert(m_active_count == 0 && "object_pool destroyed while objects are still alive"); }

    object_pool(const object_pool&) = delete;
    object_pool& operator=(const object_pool&) = delete;
    object_pool(object_pool&&) = delete;
    object_pool& operator=(object_pool&&) = delete;

    template<typename TSmartPtr, typename... Args>
    TSmartPtr acquire(Args&&... args)
    {
        node* p_node = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (! m_available_list) {
                return TSmartPtr();
            }
            p_node = m_available_list;
            m_available_list = p_node->p_next;
            ++m_active_count;
        }

        T* obj = reinterpret_cast<T*>(&p_node->storage);
        try {
            obj_traits::construct(m_alloc, obj, std::forward<Args>(args)...);
            obj->ref_counter().bind_pool(this);
        } catch (...) {
            std::lock_guard<std::mutex> lock(m_mutex);
            p_node->p_next = m_available_list;
            m_available_list = p_node;
            --m_active_count;
            throw;
        }

        return TSmartPtr(obj);
    }

    void release_object(T* ptr) noexcept
    {
        if (!ptr) {
            return;
        }

        obj_traits::destroy(m_alloc, ptr);

        node* p_node = reinterpret_cast<node*>(ptr);

        std::lock_guard<std::mutex> lock(m_mutex);
        p_node->p_next = m_available_list;
        m_available_list = p_node;
        --m_active_count;
    }

    size_t capacity() const noexcept { return m_buffer.size(); }

    size_t active_count() const noexcept
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_active_count;
    }

private:
    union node
    {
        alignas(T) std::byte storage[sizeof(T)];
        node* p_next;

        node() noexcept : p_next(nullptr) {}
        ~node() noexcept {}
    };

    using allocator_type = TAllocator;
    using node_allocator = typename std::allocator_traits<allocator_type>::template rebind_alloc<node>;
    using obj_traits = std::allocator_traits<allocator_type>;

private:
    mutable std::mutex m_mutex;
    allocator_type m_alloc;
    std::vector<node, node_allocator> m_buffer;
    node* m_available_list = nullptr;
    size_t m_active_count = 0;
};

template<typename TPool>
class intrusive_pool_ref_counter final
{
public:
    intrusive_pool_ref_counter() noexcept = default;

    intrusive_pool_ref_counter(const intrusive_pool_ref_counter&) noexcept {}
    intrusive_pool_ref_counter& operator=(const intrusive_pool_ref_counter&) noexcept { return *this; }

    void add_ref() const noexcept { m_ref_count.fetch_add(1, std::memory_order_relaxed); }

    template<typename T>
    void release(const T* p_owner) const noexcept
    {
        assert(m_p_pool != nullptr);
        if (m_ref_count.fetch_sub(1, std::memory_order_release) == 1) {
            std::atomic_thread_fence(std::memory_order_acquire);

            using element_t = typename std::remove_const<T>::type;

            TPool* p_pool = m_p_pool;
            element_t* non_const_owner = const_cast<element_t*>(p_owner);
            p_pool->release_object(non_const_owner);
        }
    }

    unsigned int use_count() const noexcept { return m_ref_count.load(std::memory_order_relaxed); }

private:
    friend TPool;

    void bind_pool(TPool* p_pool) const noexcept { m_p_pool = p_pool; }

    mutable std::atomic_uint m_ref_count{0};
    mutable TPool* m_p_pool = nullptr;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_OBJECT_POOL_H_ */
