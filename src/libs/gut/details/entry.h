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

#ifndef _LIBS_GUT_DETAILS_ENTRY_H_
#define _LIBS_GUT_DETAILS_ENTRY_H_

#include <sys/types.h>

#include <memory>
#include <string_view>

#include "gut/logging_handler.h"
#include "gut/details/constants.h"
#include "gut/details/utils/tmp_dir.h"

namespace wstux {
namespace gut {
namespace details {

class entry final
{
public:
    explicit entry(const logging_handler::ptr& p_logger);

    ~entry();

    entry(const entry&) = delete;
    entry(entry&& other) noexcept;

    entry& operator=(const entry&) = delete;
    entry& operator=(entry&&) = delete;

    void close();

    bool create(const tmp_dir::ptr& p_dir, const std::string_view& name);

    bool is_alive() const;

    bool is_open() const noexcept;

    bool is_mapped() const { return (m_map_addr != nullptr); }

    const void* map(const off64_t offset, const size_t size);

    bool move(const tmp_dir::ptr& p_new_parent_dir);

    std::string_view name() const { return std::string_view(m_name, sizeof(m_name) - 1); }

    bool open(const tmp_dir::ptr& p_parent_dir, const std::string_view& name);

    ssize_t read(const off64_t offset, char* p_buffer, size_t size);

    bool remove();

    ssize_t size() const;

    bool truncate(const size_t size);

    void unmap();

    ssize_t write(const off64_t offset, const char* p_data, const ssize_t size);

private:
    const logging_handler::ptr& m_p_logger;
    char m_name[gk_filename_buffer_size];
    int m_fd = -1;
    tmp_dir::ptr m_p_parent_dir;

    const void* m_map_addr = nullptr;
    size_t m_map_size = 0;
    off64_t m_map_offset = 0;
};

} // namespace details
} // namespace gut
} // namespace wstux

#endif /* _LIBS_GUT_DETAILS_ENTRY_H_ */
