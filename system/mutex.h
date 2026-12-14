/*
 * Operating system for Atmel AVR microcontrollers
 * Copyright (c) 2015 Konrad Kusnierz <iryont@gmail.com>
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

#ifndef OS_MUTEX_H
#define OS_MUTEX_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct OsMutex OsMutex;

// a mutex filled with zeros is a valid, unlocked one
struct OsMutex {
    // has to stay first, that is how a waiting task finds the mutex
    OsTask *waiters;
    OsTask *owner;

#if OS_CFG_MUTEX_INHERITANCE
    // next mutex locked by the same owner
    OsMutex *nextOwned;
#endif
};

void osMutexInit(OsMutex *mutex);
bool osMutexTryLock(OsMutex *mutex, OsTick timeout);
void osMutexUnlock(OsMutex *mutex);

static inline void osMutexLock(OsMutex *mutex)
{
    // a task which gets suspended stops waiting, without the mutex: try again
    while(!osMutexTryLock(mutex, OS_WAIT_FOREVER));
}

#if OS_CFG_MUTEX_INHERITANCE
// internals of the kernel
void osMutexReleaseAll(OsTask *task);
#endif

#if OS_CFG_DYNAMIC
OsMutex *osMutexCreate(void);
void osMutexDestroy(OsMutex *mutex);
#endif

#ifdef __cplusplus
}
#endif

#endif
