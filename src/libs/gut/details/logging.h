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

#ifndef _LIBS_GUT_DETAILS_LOGGING_H_
#define _LIBS_GUT_DETAILS_LOGGING_H_

#include <cstdarg>
#include <cstdio>

#include "gut/logging_handler.h"

namespace wstux {
namespace gut {
namespace details {

/**
 *  \brief  Evaluates whether logging is enabled for level on the given handler.
 *  \param  p_hdlr - the logging handler (may be nullptr).
 *  \param  lvl - severity level to query.
 *  \return true if handler is valid and can_log_fn returns true; false otherwise.
 */
[[nodiscard]] inline bool can_log(const logging_handler::ptr& p_hdlr, logging_handler::severity_level lvl) noexcept
{
    return p_hdlr && p_hdlr->can_log_fn(p_hdlr->p_this, lvl);
}

/**
 *  \brief  Formats a printf-style message into a stack buffer and forwards it to log_fn.
 *  \param  p_hdlr - the logging handler (must have non-null log_fn).
 *  \param  lvl - severity level of the message.
 *  \param  p_fmt - printf-compatible format string.
 *  \param  ... - variable arguments matching format.
 *
 *  \note   Formatted output is truncated to 255 characters plus null terminator to avoid
 *      heap allocations on the logging path.
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
inline void log(const logging_handler::ptr& p_hdlr, logging_handler::severity_level lvl, const char* __restrict__ p_fmt, ...) noexcept
{
    char buffer[512];

    va_list args;
    va_start(args, p_fmt);
    std::vsnprintf(buffer, sizeof(buffer), p_fmt, args);
    va_end(args);

    p_hdlr->log_fn(p_hdlr->p_this, lvl, buffer);
}

} // namespace details
} // namespace gut
} // namespace wstux

/**
 * \brief Internal helper macro that checks can_log() before formatting arguments.
 */
#define _GUT_LOG(logger, level, ...)                                            \
    do {                                                                        \
        if (::wstux::gut::details::can_log(logger, level)) {                    \
            ::wstux::gut::details::log(logger, level, __VA_ARGS__);             \
        }                                                                       \
    } while(0)

#define GUT_LOG_EMERG(logger,  ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::emerg,   __VA_ARGS__)
#define GUT_LOG_FATAL(logger,  ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::fatal,   __VA_ARGS__)
#define GUT_LOG_CRIT(logger,   ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::crit,    __VA_ARGS__)
#define GUT_LOG_ERROR(logger,  ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::error,   __VA_ARGS__)
#define GUT_LOG_WARN(logger,   ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::warning, __VA_ARGS__)
#define GUT_LOG_NOTICE(logger, ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::notice,  __VA_ARGS__)
#define GUT_LOG_INFO(logger,   ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::info,    __VA_ARGS__)
#define GUT_LOG_DEBUG(logger,  ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::debug,   __VA_ARGS__)
#define GUT_LOG_TRACE(logger,  ...)     _GUT_LOG(logger, ::wstux::gut::logging_handler::severity_level::trace,   __VA_ARGS__)

#endif /* _LIBS_GUT_DETAILS_LOGGING_H_ */
