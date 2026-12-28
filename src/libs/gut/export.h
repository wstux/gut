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

#ifndef _LIBS_GUT_EXPORT_H_
#define _LIBS_GUT_EXPORT_H_

#if defined(GUT_STATIC)
    #define GUT_API
    #define GUT_NO_EXPORT
#elif defined(_WIN32) || defined(__CYGWIN__)
    #if defined(GUT_EXPORTS)
        #define GUT_API __declspec(dllexport)
    #else
        #define GUT_API __declspec(dllimport)
    #endif
    #define GUT_NO_EXPORT
#elif defined(__GNUC__) || defined(__clang__)
    #define GUT_API __attribute__((visibility("default")))
    #define GUT_NO_EXPORT __attribute__((visibility("hidden")))
#else
    #define GUT_API
    #define GUT_NO_EXPORT
#endif

#endif /* _LIBS_GUT_STAGEQUEUE_H_ */
