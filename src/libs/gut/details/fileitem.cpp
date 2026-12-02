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

fileitem::fileitem(logging_handler::ptr& p_logger)
    : m_p_logger(p_logger)
{
    static_assert(sizeof(details::entry) == k_entry_size, "Size mismatch");
    static_assert(alignof(details::entry) <= alignof(std::max_align_t), "Over-aligned type!");

    ::new (m_entry) details::entry(m_p_logger);
}

fileitem::~fileitem()
{
    entry().close();
    entry().~entry();
}

details::entry& fileitem::entry() noexcept
{
    return *std::launder(reinterpret_cast<details::entry*>(m_entry));
}

const details::entry& fileitem::entry() const noexcept
{
    return *std::launder(reinterpret_cast<const details::entry*>(m_entry));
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
