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

#ifndef _LIBS_GUT_DETAILS_UTILS_MEMORY_H_
#define _LIBS_GUT_DETAILS_UTILS_MEMORY_H_

#include <cassert>
#include <cstring>
#include <mutex>
#include <memory_resource>
#include <vector>

namespace wstux {
namespace gut {
namespace details {
namespace pmr {

enum class pool_storage_policy
{
    array,
    vector
};

/**
 *  \brief  A fixed-capacity, non-thread-safe polymorphic memory resource.
 *  \tparam T - object type whose size and alignment determine the pool slot geometry.
 *  \tparam N - maximum number of simultaneously allocated objects (must be greater than 0).
 *  \tparam Policy - backing storage strategy (in-place array or heap-allocated vector).
 *
 *  \warning    Not thread-safe. External synchronization is required if accessed concurrently.
 *
 *  \details    Manages a contiguous buffer of N pre-aligned slots sized for type T,
 *      maintaining an intrusive free list for O(1) allocation and deallocation.
 *      Does not fall back to an upstream resource; throws std::bad_alloc if the pool
 *      is exhausted or if requested parameters exceed the slot constraints.
 *
 *      Supports two storage strategies via pool_storage_policy:
 *      - pool_storage_policy::array: embeds the storage buffer directly inside the object.
 *      - pool_storage_policy::vector: allocates the backing buffer once on the heap.
 *
 *      Memory allocation and deallocation strategy:
 *      - O(1) Allocation: pops a pre-aligned slot from an intrusive free list stored
 *        directly within unused blocks.
 *      - Strict Bounds (No Upstream Fallback): unlike general-purpose pools, this resource
 *        does not forward requests to an upstream allocator. If all N slots are exhausted
 *        or the requested size/alignment exceeds slot bounds, an assertion triggers in
 *        debug builds and 'std::bad_alloc' is thrown in release builds.
 *      - Safe Deallocation: validates that the returned pointer falls within the pool's
 *        aligned buffer on a valid slot boundary before pushing it back onto the free list.
 *
 *      Storage policies ('pool_storage_policy'):
 *      - 'pool_storage_policy::array': embeds the storage buffer directly inside the object
 *        (zero heap allocations, suitable for small capacities).
 *      - 'pool_storage_policy::vector': allocates the backing buffer once on the heap during
 *        construction (keeps the resource object footprint small for large types/capacities).
 */
template<typename T, std::size_t N, pool_storage_policy Policy>
class unsynchronized_pool_resource final : public std::pmr::memory_resource
{
private:
    static_assert(N > 0, "Pool capacity must be greater than zero");

    static constexpr std::size_t k_alignment = std::max(alignof(T), alignof(void*));
    static constexpr std::size_t k_block_size = (std::max(sizeof(T), sizeof(void*)) + k_alignment - 1) & ~(k_alignment - 1);
    static constexpr std::size_t k_payload_bytes = k_block_size * N;
    static constexpr std::size_t k_required_bytes = k_payload_bytes + k_alignment - 1;

    using storage_type = std::conditional_t<Policy == pool_storage_policy::vector,
        std::pmr::vector<std::byte>, std::array<std::byte, k_required_bytes>>;

public:
    /// \brief  Constructs the pool and initializes the intrusive free list of N slots.
    template<pool_storage_policy P = Policy, std::enable_if_t<P == pool_storage_policy::array, int> = 0>
    unsynchronized_pool_resource()
    {
        if constexpr (Policy == pool_storage_policy::vector) {
            m_pool.resize(k_required_bytes);
        }

        void* aligned_ptr = m_pool.data();
        std::size_t space = m_pool.size();
        [[maybe_unused]] void* res = std::align(k_alignment, k_payload_bytes, aligned_ptr, space);
        assert(res != nullptr && "Failed to align pool buffer");

        m_buffer = static_cast<std::byte*>(aligned_ptr);

        for (std::size_t i = 0; i < N - 1; ++i) {
            std::byte* current = m_buffer + i * k_block_size;
            void* next = m_buffer + (i + 1) * k_block_size;
            std::memcpy(current, &next, sizeof(void*));
        }
        std::byte* last = m_buffer + (N - 1) * k_block_size;
        void* null_next = nullptr;
        std::memcpy(last, &null_next, sizeof(void*));
        m_available_list = m_buffer;
    }

    /// \brief  Constructs the pool and initializes the intrusive free list of N slots.
    /// \param  p_upstream - upstream memory resource used to allocate the backing vector.
    template<pool_storage_policy P = Policy, std::enable_if_t<P == pool_storage_policy::vector, int> = 0>
    explicit unsynchronized_pool_resource(std::pmr::memory_resource* p_upstream)
        : m_pool(k_required_bytes, p_upstream)
    {
        assert(p_upstream != nullptr);
        void* aligned_ptr = m_pool.data();
        std::size_t space = m_pool.size();
        [[maybe_unused]] void* res = std::align(k_alignment, k_payload_bytes, aligned_ptr, space);
        assert(res != nullptr && "Failed to align pool buffer");

        m_buffer = static_cast<std::byte*>(aligned_ptr);

        for (std::size_t i = 0; i < N - 1; ++i) {
            std::byte* current = m_buffer + i * k_block_size;
            void* next = m_buffer + (i + 1) * k_block_size;
            std::memcpy(current, &next, sizeof(void*));
        }
        std::byte* last = m_buffer + (N - 1) * k_block_size;
        void* null_next = nullptr;
        std::memcpy(last, &null_next, sizeof(void*));
        m_available_list = m_buffer;
    }

    /// \brief  Destroys the memory resource.
    /// \warning    All objects allocated from this resource must be destroyed before the resource destructor runs.
    ~unsynchronized_pool_resource()  override
    {
        assert(m_active_count == 0 && "unsynchronized_pool_resource destroyed while blocks are still allocated");
    }

    unsynchronized_pool_resource(const unsynchronized_pool_resource&) = delete;
    unsynchronized_pool_resource& operator=(const unsynchronized_pool_resource&) = delete;
    unsynchronized_pool_resource(unsynchronized_pool_resource&&) = delete;
    unsynchronized_pool_resource& operator=(unsynchronized_pool_resource&&) = delete;

    /// \brief  Returns the number of currently allocated slots.
    [[nodiscard]] size_t active_count() const noexcept { return m_active_count; }

    /// \brief  Returns the aligned size of a single slot in bytes.
    [[nodiscard]] size_t block_size() const noexcept { return k_block_size; }

    /// \brief  Returns the maximum number of slots in the pool.
    [[nodiscard]] size_t capacity() const noexcept { return N; }

protected:
    /// \brief  Allocates a block of memory of a specified size and alignment.
    /// \param  bytes - the required memory size in bytes.
    /// \param  alignment - the required alignment in bytes.
    /// \return A pointer to the allocated memory block.
    /// \throws std::bad_alloc if the pool is exhausted or requested size/alignment exceeds slot bounds.
    virtual void* do_allocate(size_t bytes, size_t alignment) override
    {
        assert(bytes == sizeof(T));
        assert(bytes <= k_block_size && alignment <= k_alignment && "Requested allocation exceeds pool block parameters");
        assert(m_available_list != nullptr && "unsynchronized_pool_resource exhausted");

        if (bytes > k_block_size || alignment > k_alignment || ! m_available_list) {
            throw std::bad_alloc();
        }

        void* block = m_available_list;
        std::memcpy(&m_available_list, block, sizeof(void*));
        ++m_active_count;
        return block;
    }

    /// \brief  Returns a previously allocated slot back to the free list in O(1) time.
    /// \param  p - pointer to the memory to be freed.
    /// \param  bytes - size of the memory block to be freed, in bytes.
    /// \param  alignment - alignment of the memory block to be freed, in bytes.
    virtual void do_deallocate(void* p, [[maybe_unused]] size_t bytes, [[maybe_unused]] size_t alignment) override
    {
        if (! p) {
            return;
        }
        assert(contains(p) && "Pointer does not belong to this unsynchronized_pool_resource");
        assert((reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(m_buffer)) % k_block_size == 0
               && "Pointer is not aligned to a block boundary");
        assert(bytes == sizeof(T));
        assert(alignment <= k_alignment);

        std::memcpy(p, &m_available_list, sizeof(void*));
        m_available_list = p;
        --m_active_count;
    }

    /// \brief  Compares two memory resources for equivalence.
    /// \param  other - another 'std::pmr::memory_resource' instance.
    /// \return true if this == other; otherwise, false.
    /// \details    Two 'pool_memory_resource' instances are considered equal only if
    ///     they are the same object (identity comparison), since each pool owns its
    ///     own isolated memory buffer.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }

private:
    [[nodiscard]] bool contains(const void* ptr) const noexcept
    {
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>(m_buffer);
        const std::uintptr_t end = begin + k_payload_bytes;
        return addr >= begin && addr < end;
    }

    static storage_type create_storage([[maybe_unused]] std::pmr::memory_resource* p_upstream)
    {
        if constexpr (Policy == pool_storage_policy::vector) {
            assert(p_upstream != nullptr && "Upstream memory_resource must not be null");
            return std::pmr::vector<std::byte>(k_required_bytes, p_upstream);
        } else {
            return storage_type{};
        }
    }

private:
    storage_type m_pool;
    std::byte* m_buffer = nullptr;
    void* m_available_list = nullptr;
    std::size_t m_active_count = 0;
};

/**
 *  \brief  A deleter for 'std::unique_ptr' that deallocates memory via 'std::pmr::memory_resource'.
 *
 *  \details    When the 'std::unique_ptr' is destroyed, the deleter invokes the destructor
 *      of the object of type T and returns the raw memory-with a size of 'sizeof(T)' and
 *      an alignment of 'alignof(T)' - to the specified polymorphic memory resource.
 *
 *      Implementation details:
 *      1. Conversion to a base class ('Derived*' -> 'Base*'). The deleter’s template
 *         constructor allows for the safe conversion of 'unique_ptr<Derived>' to
 *         'unique_ptr<Base>' (provided that 'Base' has a virtual destructor).
 *      2. 'nullptr' safety. If 'resource == nullptr' (for instance, in the case of
 *         an empty 'unique_ptr'), the deleter correctly skips the memory deallocation step.
 */
template<typename T>
class pmr_unique_deleter final
{
public:
    /// \brief Default constructor.
    constexpr pmr_unique_deleter() noexcept = default;

    /// \brief  Constructs a deleter bound to a polymorphic memory resource.
    /// \param  resource - a pointer to the resource from which memory was allocated.
    explicit constexpr pmr_unique_deleter(std::pmr::memory_resource* resource) noexcept
        : m_resource(resource)
    {}

    /// \brief  Destroys the object and returns its memory to the 'std::pmr::memory_resource'.
    /// \param  ptr - pointer to the object being destroyed.
    void operator()(T* ptr) const noexcept
    {
        if (! ptr) {
            return;
        }
        assert(m_resource != nullptr && "unique_deleter has null memory_resource for non-null pointer");

        using element_t = std::remove_const_t<T>;
        static_assert(std::is_nothrow_destructible_v<element_t>, "Managed type must have a noexcept destructor");

        element_t* non_const_ptr = const_cast<element_t*>(ptr);
        non_const_ptr->~element_t();
        m_resource->deallocate(non_const_ptr, sizeof(element_t), alignof(element_t));
    }

    /// \brief  Request a pointer to the associated memory_resource.
    /// \return A pointer to the associated 'std::pmr::memory_resource'.
    [[nodiscard]] constexpr std::pmr::memory_resource* resource() const noexcept { return m_resource; }

private:
    std::pmr::memory_resource* m_resource = nullptr; ///< Memory resource
};

/// Alias ​​for 'std::unique_ptr' managed via 'std::pmr::memory_resource'
template<typename T>
using unique_ptr = std::unique_ptr<T, pmr_unique_deleter<T>>;

/**
 *  \brief  Allocates memory from a 'std::pmr::memory_resource', constructs an object
 *      of type T, and returns it as a 'unique_ptr<T>'.
 *  \param  resource - a pointer to the memory resource.
 *  \param  args - arguments to be passed to the constructor of T.
 *  \return A 'unique_ptr<T>' smart pointer that owns the created object.
 *  \tparam T - the type of the object to be created (arrays are not supported).
 *  \tparam TArgs - the types of the arguments for the constructor of T.
 *
 *  \details    This is a PMR-based equivalent of 'std::make_unique'. It provides a
 *      strong exception safety guarantee: if the constructor of T throws an exception,
 *      the allocated raw memory is immediately returned to the resource.
 */
template<typename T, typename... TArgs>
[[nodiscard]] unique_ptr<T> allocate_unique(std::pmr::memory_resource* resource, TArgs&&... args)
{
    static_assert(!std::is_array_v<T>, "allocate_unique does not support array types");
    assert(resource != nullptr && "allocate_unique requires a non-null memory_resource");

    using element_t = std::remove_const_t<T>;

    void* raw_mem = resource->allocate(sizeof(element_t), alignof(element_t));
    try {
        element_t* obj = ::new (raw_mem) element_t(std::forward<TArgs>(args)...);
        return unique_ptr<T>(obj, pmr_unique_deleter<T>(resource));
    } catch (...) {
        resource->deallocate(raw_mem, sizeof(element_t), alignof(element_t));
        throw;
    }
}

/**
 *  \brief  Overload of 'allocate_unique' that accepts a 'std::pmr::polymorphic_allocator'.
 *
 *  \details    Allows passing an already constructed 'std::pmr::polymorphic_allocator',
 *      consistent with the style used for 'std::allocate_shared' and 'allocate_intrusive'.
 */
template<typename T, typename U, typename... TArgs>
[[nodiscard]] unique_ptr<T> allocate_unique(const std::pmr::polymorphic_allocator<U>& alloc, TArgs&&... args)
{
    return allocate_unique<T>(alloc.resource(), std::forward<TArgs>(args)...);
}

class intrusive_pmr_ref_counter final
{
public:
    intrusive_pmr_ref_counter() noexcept = default;

    intrusive_pmr_ref_counter(const intrusive_pmr_ref_counter&) noexcept {}
    intrusive_pmr_ref_counter& operator=(const intrusive_pmr_ref_counter&) noexcept { return *this; }

    void add_ref() const noexcept { m_ref_count.fetch_add(1, std::memory_order_relaxed); }

    template<typename T>
    void release(const T* p_owner) const noexcept
    {
        assert(p_owner != nullptr);
        assert(m_resource != nullptr && "intrusive_pmr_ref_counter has null memory_resource");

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

#undef _GUT_HAS_FEATURE

            using element_t = std::remove_const_t<T>;
            static_assert(std::is_nothrow_destructible_v<element_t>, "Managed type must have a noexcept destructor");

            std::pmr::memory_resource* resource = m_resource;
            element_t* non_const_owner = const_cast<element_t*>(p_owner);

            non_const_owner->~element_t();
            resource->deallocate(non_const_owner, sizeof(element_t), alignof(element_t));
        }
    }

    [[nodiscard]] unsigned int use_count() const noexcept { return m_ref_count.load(std::memory_order_relaxed); }

    void bind_resource(std::pmr::memory_resource* resource) const noexcept { m_resource = resource; }

private:
    mutable std::atomic_uint m_ref_count{0};
    mutable std::pmr::memory_resource* m_resource = nullptr;
};

template<typename T, typename U, typename... TArgs>
[[nodiscard]] intrusive_ptr<T> allocate_intrusive(const std::pmr::polymorphic_allocator<U>& alloc, TArgs&&... args)
{
    static_assert(! std::is_array_v<T>, "allocate_intrusive does not support array types");

    using element_t = std::remove_const_t<T>;
    using rebound_alloc_t = typename std::allocator_traits<std::pmr::polymorphic_allocator<U>>::template rebind_alloc<element_t>;
    using alloc_traits = std::allocator_traits<rebound_alloc_t>;

    rebound_alloc_t rebound_alloc(alloc);
    element_t* raw_ptr = alloc_traits::allocate(rebound_alloc, 1);

    try {
        alloc_traits::construct(rebound_alloc, raw_ptr, std::forward<TArgs>(args)...);
        raw_ptr->ref_counter().bind_resource(rebound_alloc.resource());
    } catch (...) {
        alloc_traits::deallocate(rebound_alloc, raw_ptr, 1);
        throw;
    }
    return intrusive_ptr<T>(raw_ptr);
}

template<typename T, typename... TArgs>
[[nodiscard]] intrusive_ptr<T> allocate_intrusive(std::pmr::memory_resource* resource, TArgs&&... args)
{
    assert(resource != nullptr && "allocate_intrusive requires a non-null memory_resource");
    return allocate_intrusive<T>(std::pmr::polymorphic_allocator<std::byte>(resource), std::forward<TArgs>(args)...);
}

} // namespace pmr
} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_MEMORY_H_ */
