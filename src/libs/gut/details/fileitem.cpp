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

#include <cassert>

#include "gut/fileitem.h"
#include "gut/details/entry.h"

namespace wstux {
namespace gut {

////////////////////////////////////////////////////////////////////////////////
// struct fileitem::private_data

struct fileitem::private_data final
{
    explicit private_data(const logging_handler::ptr& logger)
        : p_logger(logger)
        , entry(logger)
    {}

    private_data(private_data&& other) noexcept
        : p_logger(other.p_logger)
        , entry(std::move(other.entry))
    {}

    const logging_handler::ptr& p_logger;
    details::entry entry;
};

////////////////////////////////////////////////////////////////////////////////
// class fileitem

fileitem::fileitem(const logging_handler::ptr& p_logger)
{
    static_assert(sizeof(private_data) == k_private_data_size, "Size mismatch");
    static_assert(alignof(private_data) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_private_data) private_data(p_logger);
}

fileitem::fileitem(fileitem&& other) noexcept
{
    ::new (m_private_data) private_data(std::move(other.impl()));
}

fileitem::~fileitem()
{
    impl().~private_data();
}

fileitem& fileitem::operator=(fileitem&& other) noexcept
{
    if (this != &other) {
        impl().~private_data();
        ::new (m_private_data) private_data(std::move(other.impl()));
    }
    return *this;
}

details::entry& fileitem::entry() noexcept
{
    return impl().entry;
}

const details::entry& fileitem::entry() const noexcept
{
    return impl().entry;
}

fileitem::private_data& fileitem::impl() noexcept
{
    return *std::launder(reinterpret_cast<private_data*>(m_private_data));
}

const fileitem::private_data& fileitem::impl() const noexcept
{
    return *std::launder(reinterpret_cast<const private_data*>(m_private_data));
}

bool fileitem::is_alive() const
{
    return entry().is_alive();
}

bool fileitem::is_mapped() const
{
    return entry().is_mapped();
}

const void* fileitem::map()
{
    const off64_t file_size = size();
    if (file_size > 0) {
        return entry().map(0, file_size);
    }
    return nullptr;
}

const void* fileitem::map(const off64_t offset, const size_t size)
{
    if (size > 0 && ((off64_t)(offset + size) > 0) && (fileitem::size() >= (off64_t)(offset + size))) {
        return entry().map(offset, size);
    }
    return nullptr;
}

ssize_t fileitem::read(const off64_t offset, char* p_buffer, const size_t size)
{
    return entry().read(offset, p_buffer, size);
}

bool fileitem::remove()
{
    if (is_mapped()) {
        return false;
    }
    return entry().remove();
}

ssize_t fileitem::size() const
{
    return entry().size();
}

bool fileitem::truncate(const size_t size)
{
    return entry().truncate(size);
}

void fileitem::unmap()
{
    entry().unmap();
}

ssize_t fileitem::write(const off64_t offset, const char* p_data, const ssize_t size)
{
    return entry().write(offset, p_data, size);
}

} // namespace gut
} // namespace wstux
