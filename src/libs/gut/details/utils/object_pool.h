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
#include <cstring>
#include <mutex>
#include <memory_resource>
#include <vector>

namespace wstux {
namespace gut {
namespace details {
namespace pmr {

/**
 *  \brief  A thread-safe storage of fixed-size raw memory blocks.
 *  \tparam TAllocator  The type of the base allocator used for allocating the primary buffer.
 *
 *  \details    This class pre-allocates a single contiguous memory buffer to store
 *      a specified number of blocks of a given size and alignment. Free blocks are
 *      managed using an intrusive singly linked list (embedded free-list): while a
 *      block is free, the first sizeof(void*) bytes of its memory are used to store
 *      a pointer to the next free block. This ensures that both allocation and
 *      deallocation operations have O(1) complexity, with no additional overhead
 *      for auxiliary management structures.
 *
 *      Implementation details:
 *      1. Support for over-alignment in C++. The standard 'std::allocator<std::byte>'
 *         does not guarantee alignment beyond 'alignof(std::max_align_t)' (typically 8 or 16 bytes).
 *         To support types with 'alignas(64)' or greater, the pool allocates a buffer
 *         with an extra '(alignment - 1)' bytes and aligns the start of the usable
 *         area using 'std::align'.
 *      2. Minimum block size and alignment step. The block size is rounded up to the
 *         nearest multiple of the alignment and is forced to be at least 'sizeof(void*)'
 *         to ensure that the free-list pointer can be stored correctly and that the
 *         required alignment is maintained for every element in an array.
 *      3. Pool lifetime. The pool does not track which specific objects have been
 *         constructed within the blocks; however, its destructor uses an 'assert' to
 *         verify that all allocated blocks have been returned.
 */
template<typename TAllocator = std::allocator<std::byte>>
class memory_resource_storage final
{
public:
    /// \brief  Constructs the pool and initializes the intrusive list of free blocks.
    /// \param  block_size - the required size of a single block in bytes.
    /// \param  alignment - the required alignment for a block in bytes (must be a power of two).
    /// \param  capacity - the maximum number of blocks in the pool (must be greater than 0).
    /// \param  alloc - an instance of an allocator used to allocate the primary buffer.
    memory_resource_storage(size_t block_size, size_t alignment, size_t capacity, const TAllocator& alloc = TAllocator())
        : m_alloc(alloc)
        , m_capacity(capacity)
    {
        assert(capacity > 0 && "Pool capacity must be greater than zero");
        assert(alignment > 0 && (alignment & (alignment - 1)) == 0 && "Alignment must be a power of two");

        // The alignment cannot be less than the alignment of a pointer, since a void*
        // is stored within a free block.
        m_alignment = std::max(alignment, alignof(void*));
        const size_t min_size = std::max(block_size, sizeof(void*));

        // Round the block size up to a multiple of m_alignment, so that each subsequent block
        // in a contiguous array also maintains the required alignment.
        assert(min_size <= std::numeric_limits<size_t>::max() - (m_alignment - 1) && "Block size overflow");
        m_block_size = (min_size + m_alignment - 1) & ~(m_alignment - 1);

        assert(m_capacity <= (std::numeric_limits<size_t>::max() - (m_alignment - 1)) / m_block_size && "Pool buffer size overflow");

        // Allocate a buffer with some extra space for manual alignment via std::align
        const size_t payload_bytes = m_block_size * m_capacity;
        m_raw_allocated_bytes = payload_bytes + m_alignment - 1;
        m_raw_buffer = byte_traits::allocate(m_alloc, m_raw_allocated_bytes);

        void* aligned_ptr = m_raw_buffer;
        size_t space = m_raw_allocated_bytes;
        void* res = std::align(m_alignment, payload_bytes, aligned_ptr, space);
        assert(res != nullptr && "Failed to align pool buffer");
        (void)res;

        m_buffer = static_cast<std::byte*>(aligned_ptr);

        // Treat the contiguous buffer as a singly linked list of free blocks
        for (size_t i = 0; i < m_capacity - 1; ++i) {
            std::byte* current = m_buffer + i * m_block_size;
            void* next = m_buffer + (i + 1) * m_block_size;
            std::memcpy(current, &next, sizeof(void*));
        }
        std::byte* last = m_buffer + (m_capacity - 1) * m_block_size;
        void* null_next = nullptr;
        std::memcpy(last, &null_next, sizeof(void*));

        m_available_list = m_buffer;
    }

    /// \brief  Destructor. Frees the pool's main memory buffer.
    /// \warning    Before destroying the pool, all allocated blocks must be returned via deallocate().
    ~memory_resource_storage()
    {
#if ! defined(NDEBUG)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            assert(m_active_count == 0 && "memory_resource_storage destroyed while blocks are still allocated");
        }
#endif
        if (m_raw_buffer) {
            byte_traits::deallocate(m_alloc, m_raw_buffer, m_raw_allocated_bytes);
        }
    }

    memory_resource_storage(const memory_resource_storage&) = delete;
    memory_resource_storage& operator=(const memory_resource_storage&) = delete;
    memory_resource_storage(memory_resource_storage&&) = delete;
    memory_resource_storage& operator=(memory_resource_storage&&) = delete;

    /// \brief  Request of the number of issued blocks.
    /// \return Current number of issued (unreturned) blocks.
    [[nodiscard]] size_t active_count() const noexcept
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_active_count;
    }

    /// \brief  Request of the actual alignment.
    /// \return The actual alignment of blocks in pool in bytes.
    [[nodiscard]] size_t alignment() const noexcept { return m_alignment; }

    /// \brief  Allocates one free memory block from the pool.
    /// \return A pointer to an aligned memory block of size block_size() bytes,
    ///     or nullptr if all blocks in the pool are currently in use.
    /// \details    This operation is thread-safe and executes in O(1) time by
    ///     removing the head from an intrusive list of free blocks.
    [[nodiscard]] void* allocate() noexcept
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_available_list) {
            return nullptr;
        }

        void* block = m_available_list;
        std::memcpy(&m_available_list, block, sizeof(void*));
        ++m_active_count;
        return block;
    }

    /// \brief  Request of the actual size of a single block in bytes.
    /// \return The actual size of a single block in bytes (including rounding for alignment).
    [[nodiscard]] size_t block_size() const noexcept { return m_block_size; }

    /// \brief  Checks whether an arbitrary address belongs to the memory range of this pool.
    /// \param  ptr - the pointer to be checked.
    /// \return true if the address falls within the aligned working area of ​​the pool's buffer; otherwise, false.
    /// \details    Used for debugging checks and for integration with std::pmr::memory_resource
    ///     to distinguish blocks belonging to the pool from memory allocated via an upstream resource.
    [[nodiscard]] bool contains(const void* ptr) const noexcept
    {
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(ptr);
        const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>(m_buffer);
        const std::uintptr_t end = begin + m_block_size * m_capacity;
        return addr >= begin && addr < end;
    }

    /// \brief  Request of the pool capacity.
    /// \return Maximum pool capacity (number of blocks).
    [[nodiscard]] size_t capacity() const noexcept { return m_capacity; }

    /// \brief  Returns a previously allocated memory block to the pool.
    /// \param  ptr - a pointer to a memory block previously obtained via allocate().
    /// \details    This operation is thread-safe and executes in O(1) time by adding
    ///     the block to the head of the free list. Passing `nullptr` is safely ignored.
    void deallocate(void* ptr) noexcept
    {
        if (! ptr) {
            return;
        }
        assert(contains(ptr) && "Pointer does not belong to this memory_resource_storage");
        assert((reinterpret_cast<std::uintptr_t>(ptr) - reinterpret_cast<std::uintptr_t>(m_buffer)) % m_block_size == 0
               && "Pointer is not aligned to a block boundary");

        std::lock_guard<std::mutex> lock(m_mutex);
        std::memcpy(ptr, &m_available_list, sizeof(void*));
        m_available_list = ptr;
        --m_active_count;
    }

private:
    using byte_allocator = typename std::allocator_traits<TAllocator>::template rebind_alloc<std::byte>;
    using byte_traits = std::allocator_traits<byte_allocator>;

    mutable std::mutex m_mutex;
    byte_allocator m_alloc;
    size_t m_capacity = 0;
    size_t m_block_size = 0;
    size_t m_alignment = 0;

    std::byte* m_raw_buffer = nullptr;
    size_t m_raw_allocated_bytes = 0;
    std::byte* m_buffer = nullptr;

    void* m_available_list = nullptr;
    size_t m_active_count = 0;
};

/**
 *  \brief  A thread-safe, typed object pool with support for smart pointers.
 *  \tparam T - the type of objects stored in the pool.
 *  \tparam TAllocator - the type of allocator used for pool memory allocation, object construction.
 *
 *  \details    This class combines raw memory management with the lifecycle management
 *      of objects of type T (invoking constructors and destructors via 'std::allocator_traits').
 *      When a smart pointer is destroyed, the object is automatically destroyed, and
 *      its memory slot is returned to the pool without invoking the system memory manager.
 *
 *      Supported ownership models:
 *      - 'object_pool::unique_ptr' (std::unique_ptr<T, deleter>) - exclusive ownership
 *        with zero overhead (the deleter size is equal to the size of a single pointer).
 *      - 'std::shared_ptr<T>' - shared ownership. The 'shared_ptr' control block is
 *        allocated using the provided allocator TAllocator, avoiding the global 'operator new'.
 *      - 'intrusive_ptr<T>' - intrusive ownership for classes that contain an
 *        'intrusive_pool_ref_counter'.
 *
 *      Implementation details:
 *      1. Construction outside the critical section. The mutex is held only while
 *         retrieving a raw memory block from the 'memory_resource_storage'. The constructor
 *         for T is invoked without holding the lock, ensuring that a lengthy object
 *         initialization does not block other threads.
 *      2. Strong exception safety guarantee. If the constructor for T or the allocation
 *         of a 'std::shared_ptr' control block throws an exception, the acquired memory
 *         slot is guaranteed to be returned to the pool, preventing any loss of capacity.
 *      3. Decoupling from an intrusive reference counter. The binding 'obj->ref_counter().bind_pool(this)'
 *         is performed conditionally via constexpr condition (detail::has_ref_counter<T>::value).
 */
template<typename T, typename TAllocator = std::allocator<T>>
class object_pool final
{
public:
    /**
     *  \brief  A deleter functor for 'std::unique_ptr' and 'std::shared_ptr'.
     *  \details    Replaces 'std::function<void(T*)>', avoiding dynamic allocations
     *      and virtual calls when returning an object to the pool.
     */
    struct deleter final
    {
        object_pool* pool = nullptr;

        void operator()(T* ptr) const noexcept
        {
            if (pool && ptr) {
                pool->release_object(ptr);
            }
        }
    };

    using unique_ptr = std::unique_ptr<T, deleter>;
    using shared_ptr = std::shared_ptr<T>;

public:
    /// \brief Constructor. Creates an object pool with a specified capacity.
    /// \param capacity - the maximum number of objects that can exist in the pool simultaneously.
    /// \param alloc - an instance of the allocator.
    explicit object_pool(size_t capacity, const TAllocator& alloc = TAllocator())
        : m_alloc(alloc)
        , m_pool(sizeof(T), alignof(T), capacity, alloc)
    {}

    ~object_pool() = default;

    object_pool(const object_pool&) = delete;
    object_pool& operator=(const object_pool&) = delete;
    object_pool(object_pool&&) = delete;
    object_pool& operator=(object_pool&&) = delete;

    /// \brief  A universal factory method that selects an ownership strategy based on the type TSmartPtr.
    /// \param  args - arguments to be passed to the constructor of T.
    /// \tparam TSmartPtr - the requested smart pointer type (unique_ptr, shared_ptr, or intrusive_ptr).
    /// \tparam TArgs - the argument types for the constructor of T.
    /// \return An instance of the requested smart pointer.
    /// \details    Dispatches the call at compile time to either acquire_unique(), acquire_shared(),
    ///     or acquire_intrusive(), depending on the provided template parameter.
    template<typename TSmartPtr, typename... TArgs>
    [[nodiscard]] TSmartPtr acquire(TArgs&&... args)
    {
        static_assert(! std::is_pointer_v<TSmartPtr>, "Raw pointers are not supported by acquire()");

        if constexpr (std::is_same_v<TSmartPtr, unique_ptr>) {
            return acquire_unique(std::forward<TArgs>(args)...);
        } else if constexpr (std::is_same_v<TSmartPtr, shared_ptr>) {
            return acquire_shared(std::forward<TArgs>(args)...);
        } else {
            return acquire_intrusive<TSmartPtr>(std::forward<TArgs>(args)...);
        }
    }

    [[nodiscard]] size_t active_count() const noexcept { return m_pool.active_count(); }

    [[nodiscard]] size_t capacity() const noexcept { return m_pool.capacity(); }

    /// \brief  Invokes the object's destructor and returns the memory block it occupied to the pool.
    /// \param  ptr - a pointer to an object belonging to this pool. Ignored if it is nullptr.
    /// \note   Typically called automatically by a smart pointer's deleter or an intrusive reference counter.
    void release_object(T* ptr) noexcept
    {
        if (ptr) {
            obj_traits::destroy(m_alloc, ptr);
            m_pool.deallocate(ptr);
        }
    }

private:
    using allocator_type = TAllocator;
    using obj_traits = std::allocator_traits<allocator_type>;

    /**
     *  \brief  Trait for checking whether type U has a ref_counter() method.
     *  \details    Allows the pool to determine, at compile time, whether an object
     *      supports intrusive reference counting (intrusive_pool_ref_counter),
     *      without imposing this requirement on ordinary types used with std::unique_ptr
     *      or std::shared_ptr.
     */
    template<typename U, typename = void> struct has_ref_counter : std::false_type {};
    template<typename U> struct has_ref_counter<U, std::void_t<decltype(std::declval<U&>().ref_counter())>> : std::true_type {};

private:
    /// \brief  Creates an object in the pool and returns it as an unique_ptr.
    /// \param  args - the arguments to be passed to the constructor of T.
    /// \return A unique_ptr to the created object, or an empty pointer if the pool is exhausted.
    /// \tparam TArgs - The types of the arguments for the constructor of T.
    template<typename... TArgs>
    unique_ptr acquire_unique(TArgs&&... args)
    {
        T* obj = create_object(std::forward<TArgs>(args)...);
        return unique_ptr(obj, deleter{obj ? this : nullptr});
    }

    /// \brief  Creates an object within the pool and returns it as a std::shared_ptr<T>.
    /// \param  args - the arguments to be passed to the constructor of T.
    /// \tparam TArgs - the types of the arguments for the constructor of T.
    /// \return A std::shared_ptr<T> pointer, or nullptr if the pool is exhausted.
    /// \details    Uses a custom deleter to return the object to the pool, and employs
    ///     the provided allocator to allocate the std::shared_ptr control block.
    template<typename... TArgs>
    shared_ptr acquire_shared(TArgs&&... args)
    {
        T* obj = create_object(std::forward<TArgs>(args)...);
        if (! obj) {
            return nullptr;
        }

        try {
            return shared_ptr(obj, deleter{this}, m_alloc);
        } catch (...) {
            release_object(obj);
            throw;
        }
    }

    /// \brief  Creates an object in the pool and wraps it in an intrusive smart pointer.
    /// \param  args - the arguments to be passed to the constructor of T.
    /// \tparam TIntrusivePtr The type of the intrusive pointer.
    /// \tparam TArgs - the types of the constructor arguments for T.
    /// \return An instance of TIntrusivePtr, or an empty pointer if the pool is exhausted.
    template<typename TIntrusivePtr, typename... TArgs>
    TIntrusivePtr acquire_intrusive(TArgs&&... args)
    {
        static_assert(has_ref_counter<T>::value, "Type T must implement ref_counter() to be used with intrusive_ptr");
        static_assert(std::is_nothrow_constructible_v<TIntrusivePtr, T*>,
                      "Intrusive pointer constructor from raw pointer must be noexcept");

        T* obj = create_object(std::forward<TArgs>(args)...);
        return TIntrusivePtr(obj);
    }

    /// \brief  Allocates a block of memory from the underlying pool and constructs an object of type T within it.
    /// \param  args - the constructor arguments.
    /// \tparam TArgs - the types of the constructor arguments for T.
    /// \return A raw pointer to the constructed object, or nullptr if there is no space available in the pool.
    template<typename... TArgs>
    T* create_object(TArgs&&... args)
    {
        void* raw_mem = m_pool.allocate();
        if (! raw_mem) {
            return nullptr;
        }

        T* obj = static_cast<T*>(raw_mem);
        try {
            obj_traits::construct(m_alloc, obj, std::forward<TArgs>(args)...);

            if constexpr (has_ref_counter<T>::value) {
                obj->ref_counter().bind_pool(this);
            }
        } catch (...) {
            m_pool.deallocate(raw_mem);
            throw;
        }

        return obj;
    }

private:
    allocator_type m_alloc; ///< Allocator for constructing/destroying T and control blocks.
    memory_resource_storage<allocator_type> m_pool; ///< Basic thread-safe raw memory pool.
};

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
        std::vector<std::byte>, std::array<std::byte, k_required_bytes>>;

public:
    /// \brief  Constructs the pool and initializes the intrusive free list of N slots.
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

private:
    storage_type m_pool;
    std::byte* m_buffer = nullptr;
    void* m_available_list = nullptr;
    std::size_t m_active_count = 0;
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
class unique_deleter final
{
public:
    /// \brief Default constructor.
    constexpr unique_deleter() noexcept = default;

    /// \brief  Constructs a deleter bound to a polymorphic memory resource.
    /// \param  resource - a pointer to the resource from which memory was allocated.
    explicit constexpr unique_deleter(std::pmr::memory_resource* resource) noexcept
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
using unique_ptr = std::unique_ptr<T, unique_deleter<T>>;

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
        return unique_ptr<T>(obj, unique_deleter<T>(resource));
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

} // namespace pmr
} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_UTILS_OBJECT_POOL_H_ */
