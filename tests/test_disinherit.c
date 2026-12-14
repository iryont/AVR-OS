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

// Mutex: the owner has no reason to hurry once the task which made it hurry
// does not wait for the mutex anymore, whatever the reason: it gave up, it
// has been deleted or suspended, or it is not that important anymore.

// VARIANT: noaging -DOS_CFG_AGING=0
// VARIANT: norobin -DOS_CFG_ROUND_ROBIN=0 -DOS_CFG_AGING=0

#include "test.h"

#define TASKS 4

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];
static uint8_t memory[TASKS][OS_TASK_MEMORY(TEST_STACK)];
static OsTask *tasks[TASKS];

static OsMutex mutex;
static OsMutex second;

static volatile OsTick start;
static volatile uint16_t waited;
static volatile uint16_t ranAt;
static volatile uint8_t failures = 0;

static void spawn(uint8_t id, void (*function)(void*), void *param, uint8_t priority)
{
    tasks[id] = osTaskCreate(function, param, memory[id], sizeof(memory[id]), priority);
    TEST_ASSERT(tasks[id] != NULL);
}

// waits until all the tasks are gone
static void join(void)
{
    for(uint8_t i = 0; i < TASKS; i++) {
        while(tasks[i] && osTaskGetState(tasks[i]) != OS_TASK_DEAD)
            osDelay(1);

        tasks[i] = NULL;
    }
}

// keeps the mutex for 20 ticks, all of them spent working
static void owner(void *param)
{
    (void)param;

    osMutexLock(&mutex);
    testWork(20);
    osMutexUnlock(&mutex);
}

// waits for the mutex as long as it takes
static void waiter(void *param)
{
    (void)param;

    osDelay(2);
    osMutexLock(&mutex);
    osMutexUnlock(&mutex);
}

// waits for the mutex for a while
static void impatient(void *param)
{
    OsMutex *wanted = (OsMutex*)param;

    osDelay(2);

    OsTick before = osTickCount();
    if(osMutexTryLock(wanted, 3))
        osMutexUnlock(wanted);

    waited = osTickCount() - before;
}

#if (OS_CFG_ROUND_ROBIN || OS_CFG_AGING) && defined(__OPTIMIZE__)
// owns one mutex and waits for another one
static void middle(void *param)
{
    (void)param;

    osDelay(1);
    osMutexLock(&second);
    osMutexLock(&mutex);
    osMutexUnlock(&mutex);
    osMutexUnlock(&second);
}
#endif

// has nothing to do with the mutex, it is just more important than its owner
static void bystander(void *param)
{
    (void)param;

    osDelay(6);
    ranAt = osTickCount() - start;
}

static void begin(void)
{
    // we are woken up right after the tick
    osDelay(1);
    start = osTickCount();
    ranAt = 0;
    waited = 0;
}

static void check(const char *name, uint16_t value, uint16_t expected)
{
    testNumber(name, value);

    if(value != expected)
        failures++;
}

static void mainTask(void *param)
{
    (void)param;

    // the task which waits for the mutex gives up: it is back right away
    begin();
    spawn(0, owner, NULL, 1);
    spawn(1, impatient, &mutex, 5);
    join();
    check("gave up after (3)", waited, 3);

    // the task which waits for the mutex gets deleted: the owner of the mutex
    // is the least important task again, it does not hold anybody back
    begin();
    spawn(0, owner, NULL, 1);
    spawn(1, waiter, NULL, 5);
    spawn(3, bystander, NULL, 3);
    osDelay(4);
    TEST_ASSERT(mutex.waiters == tasks[1]);
    osTaskDelete(tasks[1]);
    join();
    check("waiter deleted, bystander runs at (6)", ranAt, 6);

    // suspended
    begin();
    spawn(0, owner, NULL, 1);
    spawn(1, waiter, NULL, 5);
    spawn(3, bystander, NULL, 3);
    osDelay(4);
    TEST_ASSERT(mutex.waiters == tasks[1]);
    osTaskSuspend(tasks[1]);
    osDelay(30);
    osTaskDelete(tasks[1]);
    join();
    check("waiter suspended, bystander runs at (6)", ranAt, 6);

    // less important than the bystander
    begin();
    spawn(0, owner, NULL, 1);
    spawn(1, waiter, NULL, 5);
    spawn(3, bystander, NULL, 3);
    osDelay(4);
    TEST_ASSERT(mutex.waiters == tasks[1]);
    osTaskSetPriority(tasks[1], 2);
    join();
    check("waiter less important, bystander runs at (6)", ranAt, 6);

#if (OS_CFG_ROUND_ROBIN || OS_CFG_AGING) && defined(__OPTIMIZE__)
    // (code which is not optimized is too slow for the schedule below)
    // chain: the most important task waits for the second mutex, its owner
    // waits for the first one. The most important task gives up.
    // (with neither round robin nor aging it does not get the processor back
    // until the first mutex is unlocked: its owner keeps on running as long
    // as the task in the middle is important, which is up to the task which
    // gave up - and the one which gave up is not more important than they are)
    begin();
    spawn(0, owner, NULL, 1);
    spawn(1, middle, NULL, 2);
    spawn(2, impatient, &second, 5);
    spawn(3, bystander, NULL, 3);
    join();
    check("chain, gave up after (3)", waited, 3);
    check("chain, bystander runs at (6)", ranAt, 6);
#endif

    TEST_ASSERT(mutex.owner == NULL && mutex.waiters == NULL);
    TEST_ASSERT(second.owner == NULL && second.waiters == NULL);

    TEST_ASSERT(failures == 0);
    testPass();
}

int main(void)
{
    osInit();

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
