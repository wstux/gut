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

#ifndef _LIBS_GUT_DETAILS_UTILS_INTRUSIVE_PTR_H_
#define _LIBS_GUT_DETAILS_UTILS_INTRUSIVE_PTR_H_

#include <array>
#include <atomic>
#include <mutex>
#include <type_traits>

namespace wstux {
namespace gut {
namespace details {

/**
 *  \brief  Lightweight, thread-safe intrusive smart pointer.
 *  \tparam T - managed pointee type. Must provide intrusive_ptr_add_ref(T*) and
 *      intrusive_ptr_release(T*) found via ADL.
 *
 *  \details    Zero-overhead smart pointer (sizeof(intrusive_ptr<T>) == sizeof(T*))
 *      that stores its reference count directly inside the managed object rather than
 *      in a separate control block.
 *
 *      Thread-safety guarantees:
 *      - Multiple intrusive_ptr instances pointing to the same object may be safely
 *        copied, moved, and destroyed concurrently across threads (assuming atomic
 *        reference counting in intrusive_ptr_add_ref/intrusive_ptr_release).
 *      - Concurrent reads and writes to the same intrusive_ptr variable require
 *        external synchronization or atomic_load/atomic_store helpers.
 */
template<typename T>
class intrusive_ptr
{
public:
    typedef T element_type;

    /// \brief  Constructs a null intrusive_ptr.
    intrusive_ptr() noexcept
        : m_ptr(nullptr)
    {}

    /// \brief  Constructs an intrusive_ptr taking ownership of ptr and incrementing its reference count.
    explicit intrusive_ptr(element_type* ptr) noexcept
        : m_ptr(ptr)
    {
        if (m_ptr != nullptr) {
            intrusive_ptr_add_ref(m_ptr);
        }
    }

    /// \brief  Copy constructor; increments the reference count if non-null.
    intrusive_ptr(const intrusive_ptr& rhs) noexcept
        : m_ptr(rhs.m_ptr)
    {
        if (m_ptr != nullptr) {
            intrusive_ptr_add_ref(m_ptr);
        }
    }

    /// \brief  Converting copy constructor from a compatible pointer type U*.
    template<typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
    intrusive_ptr(const intrusive_ptr<U>& rhs) noexcept
        : m_ptr(rhs.m_ptr)
    {
        if (m_ptr != nullptr) {
            intrusive_ptr_add_ref(m_ptr);
        }
    }

    /// \brief  Move constructor; transfers ownership without modifying the reference count.
    intrusive_ptr(intrusive_ptr&& rhs) noexcept
        : m_ptr(rhs.m_ptr)
    {
        rhs.m_ptr = nullptr;
    }

    /// \brief  Converting move constructor from a compatible pointer type U*.
    template<typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
    intrusive_ptr(intrusive_ptr<U>&& rhs) noexcept
        : m_ptr(rhs.m_ptr)
    {
        rhs.m_ptr = nullptr;
    }

    /// \brief  Destructor; decrements the reference count if non-null.
    ~intrusive_ptr() noexcept
    {
        if (m_ptr != nullptr) {
            intrusive_ptr_release(m_ptr);
        }
    }

    /// \brief  Copy assignment operator.
    intrusive_ptr& operator=(const intrusive_ptr& rhs) noexcept
    {
        intrusive_ptr(rhs).swap(*this);
        return *this;
    }

    /// \brief  Move assignment operator.
    intrusive_ptr& operator=(intrusive_ptr&& rhs) noexcept
    {
        intrusive_ptr(std::move(rhs)).swap(*this);
        return *this;
    }

    /// \brief  Assigns a raw pointer, adjusting reference counts accordingly.
    intrusive_ptr& operator=(element_type* rhs) noexcept
    {
        intrusive_ptr(rhs).swap(*this);
        return *this;
    }

    /// \brief  Dereferences the managed object (must not be null).
    [[nodiscard]] element_type& operator*() const noexcept { assert(m_ptr != nullptr); return *m_ptr; }

    /// \brief  Returns the raw pointer for member access (must not be null).
    [[nodiscard]] element_type* operator->() const noexcept { assert(m_ptr != nullptr); return m_ptr; }

    /// \brief  Checks whether the pointer is null.
    [[nodiscard]] bool operator!() const noexcept { return m_ptr == nullptr; }

    /// \brief  Checks whether the pointer is non-null.
    [[nodiscard]] explicit operator bool() const noexcept { return m_ptr != nullptr; }

    /// \brief  Returns the underlying raw pointer without modifying the reference count.
    [[nodiscard]] element_type* get() const noexcept { return m_ptr; }

    /// \brief  Exchanges the stored pointers between this and rhs.
    void swap(intrusive_ptr& rhs) noexcept
    {
        element_type* p_tmp = m_ptr;
        m_ptr = rhs.m_ptr;
        rhs.m_ptr = p_tmp;
    }

    /// \brief  Releases ownership and resets the pointer to null.
    void reset() noexcept { intrusive_ptr().swap(*this); }

    /// \brief  Replaces the managed object with rhs.
    void reset(element_type* rhs) noexcept { intrusive_ptr(rhs).swap(*this); }

    /// \brief  Returns the current reference count of the managed object, or 0 if null.
    [[nodiscard]] unsigned int use_count() const noexcept { return m_ptr ? m_ptr->use_count() : 0; }

private:
    template<typename U>
    friend class intrusive_ptr;

private:
    element_type* m_ptr;
};

template<typename T, typename U>
[[nodiscard]] inline bool operator==(const intrusive_ptr<T>& lhs, const intrusive_ptr<U>& rhs) noexcept
{
    return lhs.get() == rhs.get();
}

template<typename T, typename U>
[[nodiscard]] inline bool operator!=(const intrusive_ptr<T>& lhs, const intrusive_ptr<U>& rhs) noexcept
{
    return lhs.get() != rhs.get();
}

template<typename T, typename U>
[[nodiscard]] inline bool operator==(const intrusive_ptr<T>& lhs, const U* rhs) noexcept
{
    return lhs.get() == rhs;
}

template<typename T, typename U>
[[nodiscard]] inline bool operator!=(const intrusive_ptr<T>& lhs, const U* rhs) noexcept
{
    return lhs.get() != rhs;
}

template<typename T, typename U>
[[nodiscard]] inline bool operator==(const T* lhs, const intrusive_ptr<U>& rhs) noexcept
{
    return lhs == rhs.get();
}

template<typename T, typename U>
[[nodiscard]] inline bool operator!=(const T* lhs, const intrusive_ptr<U>& rhs) noexcept
{
    return lhs != rhs.get();
}

/**
 *  \brief  Allocates an object of type T using alloc and wraps it in an intrusive_ptr<T>.
 *
 *  \details    Provides strong exception safety: deallocates raw memory if construction throws.
 */
template<typename T, typename Allocator, typename... TArgs>
[[nodiscard]] intrusive_ptr<T> allocate_intrusive(const Allocator& alloc, TArgs&&... args)
{
    static_assert(! std::is_array_v<T>, "allocate_intrusive does not support array types");

    using element_t = typename std::remove_const<T>::type;
    using rebound_alloc_t = typename std::allocator_traits<Allocator>::template rebind_alloc<element_t>;
    using alloc_traits = std::allocator_traits<rebound_alloc_t>;

    rebound_alloc_t rebound_alloc(alloc);
    element_t* raw_ptr = alloc_traits::allocate(rebound_alloc, 1);

    try {
        alloc_traits::construct(rebound_alloc, raw_ptr, std::forward<TArgs>(args)...);
    } catch (...) {
        alloc_traits::deallocate(rebound_alloc, raw_ptr, 1);
        throw;
    }
    return intrusive_ptr<T>(raw_ptr);
}

/**
 *  \brief  Constructs an object of type T using std::allocator and wraps it in an intrusive_ptr<T>.
 */
template<typename T, typename... TArgs>
[[nodiscard]] intrusive_ptr<T> make_intrusive(TArgs&&... args)
{
    return allocate_intrusive<T>(std::allocator<T>{}, std::forward<TArgs>(args)...);
}

/**
 *  \brief  Thread-safe intrusive reference counter mixin with Empty Base Optimization (EBO)
 *      for stateless allocators.
 */
template<typename TAllocator = std::allocator<void>>
class intrusive_ref_counter final : private TAllocator
{
public:
    explicit intrusive_ref_counter(const TAllocator& alloc = TAllocator()) noexcept
        : TAllocator(alloc)
        , m_ref_count(0)
    {}

    intrusive_ref_counter(const intrusive_ref_counter& rhs) noexcept
        : TAllocator(rhs)
        , m_ref_count(0)
    {}

    intrusive_ref_counter& operator=(const intrusive_ref_counter&) noexcept { return *this; }

    /// \brief  Atomically increments the reference count.
    void add_ref() const noexcept { m_ref_count.fetch_add(1, std::memory_order_relaxed); }

    /// \brief  Atomically decrements the reference count and destroys/deallocates p_owner on zero.
    template<typename T>
    void release(const T* p_owner) const noexcept
    {
        assert(p_owner != nullptr);

#if defined(__has_feature)
    #define _GUT_HAS_FEATURE(x) __has_feature(x)
#else
    #define _GUT_HAS_FEATURE(x) 0
#endif

#if _GUT_HAS_FEATURE(thread_sanitizer) || defined(__SANITIZE_THREAD__)
        if (m_ref_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
#else
        if (m_ref_count.fetch_sub(1, std::memory_order_release) == 1) {
            std::atomic_thread_fence(std::memory_order_acquire);
#endif
        //if (m_ref_count.fetch_sub(1, std::memory_order_release) == 1) {
            //std::atomic_thread_fence(std::memory_order_acquire);

#undef _GUT_HAS_FEATURE

            using element_t = typename std::remove_const<T>::type;
            using rebound_alloc_t = typename std::allocator_traits<TAllocator>::template rebind_alloc<element_t>;
            using alloc_traits = std::allocator_traits<rebound_alloc_t>;

            static_assert(std::is_nothrow_destructible_v<element_t>, "Managed type must have a noexcept destructor");

            rebound_alloc_t alloc(static_cast<const TAllocator&>(*this));
            element_t* non_const_owner = const_cast<element_t*>(p_owner);

            alloc_traits::destroy(alloc, non_const_owner);
            alloc_traits::deallocate(alloc, non_const_owner, 1);
        }
    }

    /// \brief  Returns the current reference count.
    [[nodiscard]] unsigned int use_count() const noexcept { return m_ref_count.load(std::memory_order_relaxed); }

private:
    mutable std::atomic_uint m_ref_count;
};

/// \brief  Returns a striped spin-table mutex hashed by pointer address for atomic intrusive_ptr operations.
inline std::mutex& get_intrusive_ptr_mutex(const void* ptr) noexcept
{
    static constexpr size_t k_pool_size = 16;
    static std::array<std::mutex, k_pool_size> mutexes;
    const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
    return mutexes[(addr >> 4) & (k_pool_size - 1)];
}

/**
 *  \brief  Atomically loads a copy of the intrusive_ptr pointed to by p_ptr.
 *  \details    Uses a striped mutex pool (similar to libstdc++'s std::shared_ptr
 *      atomic operations) so the reference count is incremented safely while holding
 *      the lock.
 */
template<typename T>
[[nodiscard]] intrusive_ptr<T> atomic_load(const intrusive_ptr<T>* p_ptr) noexcept
{
    assert(p_ptr != nullptr);
    std::lock_guard<std::mutex> lock(get_intrusive_ptr_mutex(p_ptr));
    return *p_ptr;
}

/**
 *  \brief  Atomically replaces the intrusive_ptr pointed to by p_ptr with desired.
 *  \details    Destroys the previously held pointer outside the lock to prevent potential
 *      deadlocks or lock contention during object teardown.
 */
template<typename T>
void atomic_store(intrusive_ptr<T>* p_ptr, intrusive_ptr<T> desired) noexcept
{
    assert(p_ptr != nullptr);
    intrusive_ptr<T> old;
    {
        std::lock_guard<std::mutex> lock(get_intrusive_ptr_mutex(p_ptr));
        old = std::move(*p_ptr);
        *p_ptr = std::move(desired);
    }
}

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_INTRUSIVE_PTR_H_ */
