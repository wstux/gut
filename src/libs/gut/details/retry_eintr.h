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

#ifndef _LIBS_GUT_DETAILS_RETRY_EINTR_H_
#define _LIBS_GUT_DETAILS_RETRY_EINTR_H_

#include <cerrno>

/**
 *  \brief  R-executes a POSIX system call expression while it fails with EINTR.
 *  \param  expr - system call expression returning a signed integral status (-1 on error).
 *  \return The final non-EINTR result of expr cast to long int.
 *
 *  \warning    Do **not** wrap ::close() in RETRY_EINTR on Linux: the kernel
 *      unconditionally releases the file descriptor before returning EINTR, so
 *      retrying close() risks closing a descriptor newly acquired by another
 *      thread.
 */
#define RETRY_EINTR(expr)                                                       \
    __extension__ ({                                                            \
        long int __rc;                                                          \
        do {                                                                    \
            __rc = static_cast<long int>(expr);                                 \
        } while (__rc == -1L && errno == EINTR);                                \
        __rc;                                                                   \
    })

/**
 *  \brief  Evaluates to true if fd represents a valid non-negative file descriptor.
 */
#define __GUT_IS_OPEN_FD(fd)        ((fd) >= 0)

/**
 *  \brief  Closes an open file descriptor and resets it to -1.
 *  \param  fd - lvalue file descriptor variable to close.
 *  \return true if ::close() succeeded; false if fd was already closed or
 *      ::close() reported an I/O error.
 *
 *  \note   On POSIX/Linux, the descriptor is invalidated by the kernel even when
 *      ::close() returns -1, so fd is unconditionally reset to -1.
 */
#define __GUT_CLOSE_FD(fd)                                                      \
    __extension__ ({                                                            \
        bool __rc = false;                                                      \
        if (__GUT_IS_OPEN_FD(fd)) {                                             \
            __rc = (::close(fd) == 0);                                          \
            (fd) = -1;                                                          \
        }                                                                       \
        __rc;                                                                   \
    })

/**
 *  \brief  Attempts to acquire a non-blocking advisory ::flock on fd.
 *  \param  fd - open file descriptor to lock.
 *  \param  is_exclusive - true for LOCK_EX, false for LOCK_SH.
 *  \return true if the lock was acquired; false otherwise (e.g., EWOULDBLOCK).
 */
#define __GUT_LOCK_FD(fd, is_exclusive)                                         \
    __extension__ ({                                                            \
        bool __rc = (RETRY_EINTR(::flock((fd), LOCK_NB |                        \
            ((is_exclusive) ? LOCK_EX : LOCK_SH))) == 0);                       \
        __rc;                                                                   \
    })

/**
 *  \brief  Releases an advisory ::flock held on fd.
 *  \param  fd - open file descriptor to unlock.
 *  \return true if the lock was released; false on error.
 */
#define __GUT_UNLOCK_FD(fd)                                                     \
    __extension__ ({                                                            \
        bool __rc = (RETRY_EINTR(::flock((fd), LOCK_NB | LOCK_UN)) == 0);       \
        __rc;                                                                   \
    })

#endif /* _LIBS_GUT_DETAILS_RETRY_EINTR_H_ */
