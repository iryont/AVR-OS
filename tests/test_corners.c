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

// corners the other tests do not reach. Each part of this test is here
// because the kernel could be broken in that very place without any other
// test noticing it.

// VARIANT: noaging -DOS_CFG_AGING=0
// VARIANT: minimal -DOS_CFG_AGING=0 -DOS_CFG_MUTEX_INHERITANCE=0 -DOS_CFG_STACK_CHECK=0 -DOS_CFG_DYNAMIC=0 -DOS_CFG_TIMERS=0

#include <string.h>
#include "test.h"

#define TASKS 4

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];
static uint8_t memory[TASKS][OS_TASK_MEMORY(TEST_STACK)];
static OsTask *tasks[TASKS];

static OsSemaphore semaphore;
static OsMutex mutex;

static OsQueue queue;
static uint8_t queueBuffer[OS_QUEUE_MEMORY(sizeof(uint16_t), 1)];

static OsPool pool;
static uint8_t poolMemory[OS_POOL_MEMORY(6, 4) + 2];

static volatile char order[16];
static volatile uint8_t orders = 0;

static volatile uint8_t results[2];
static volatile uint8_t done = 0;
static volatile uint8_t release = 0;
static volatile uint16_t got = 0;

static volatile uint8_t mode = 0;
static OsTask *interrupted = NULL;
static OsTick interruptedAt = 0;
static volatile uint16_t continued = 0;
static volatile uint16_t replaced = 0;
static volatile uint16_t fetched = 0;

static void mark(char id)
{
    OS_CRITICAL {
        order[orders++] = id;
        order[orders] = 0;
    }
}

static void expect(const char *expected)
{
    if(strcmp((const char*)order, expected) != 0) {
        testPrint((const char*)order);
        testPrint(expected);
        testFail(0);
    }

    orders = 0;
}

static void spawn(uint8_t id, void (*function)(void*), void *param, uint8_t priority)
{
    tasks[id] = osTaskCreate(function, param, memory[id], sizeof(memory[id]), priority);
    TEST_ASSERT(tasks[id] != NULL);
}

// Waits until the task is gone, its memory is not ours before that. A delay
// is not enough: the next tick might be a few cycles away, which wakes us
// up before a less important task gets anywhere.
static void join(uint8_t id)
{
    while(osTaskGetState(tasks[id]) != OS_TASK_DEAD)
        osDelay(1);
}

// priority the scheduler goes by, which is not always the one the task was given
static uint8_t effective(uint8_t id)
{
    uint8_t priority;

    OS_CRITICAL {
        priority = tasks[id]->priority;
    }

    return priority;
}

static void idle(void *param)
{
    (void)param;
    osTaskSuspend(NULL);
}

static void spin(void *param)
{
    (void)param;

    while(!release);
}

static void sleeper(void *param)
{
    osDelay(5);
    mark((char)(uintptr_t)param);
}

static void punctual(void *param)
{
    (void)param;

    // the deadline is this very tick
    OsTick wake = osTickCount() - 10;
    osDelayUntil(&wake, 10);

    done = 1;
}

static void twice(void *param)
{
    (void)param;

    results[0] = osSemaphoreTake(&semaphore, OS_WAIT_FOREVER);
    results[1] = osSemaphoreTake(&semaphore, OS_WAIT_FOREVER);
    done = 1;
}

#if OS_CFG_AGING
static void patient(void *param)
{
    mark((char)(uintptr_t)param);
    osSemaphoreTake(&semaphore, OS_WAIT_FOREVER);
}
#endif

static void holder(void *param)
{
    (void)param;

    osMutexLock(&mutex);
    osTaskSuspend(NULL);
    osMutexUnlock(&mutex);
}

#if OS_CFG_MUTEX_INHERITANCE
static OsSemaphore gate;

static void waiter(void *param)
{
    (void)param;

    osMutexLock(&mutex);
    osMutexUnlock(&mutex);
}

static void gated(void *param)
{
    (void)param;

    osMutexLock(&mutex);
    osSemaphoreTake(&gate, OS_WAIT_FOREVER);
    osMutexUnlock(&mutex);
}
#endif

#if OS_CFG_MUTEX_INHERITANCE && OS_CFG_ROUND_ROBIN
static void busy(void *param)
{
    (void)param;

    osMutexLock(&mutex);

    while(!release);

    osMutexUnlock(&mutex);
}

static void impatient(void *param)
{
    (void)param;

    // the owner is in a hurry as long as we wait and not a moment longer
    TEST_ASSERT(!osMutexTryLock(&mutex, 3));
    TEST_ASSERT(effective(0) == 1);

    done = 1;
}
#endif

static void receiver(void *param)
{
    (void)param;

    uint16_t message;
    TEST_ASSERT(osQueueReceive(&queue, &message, OS_WAIT_FOREVER));
    got = message;
}

static void sender(void *param)
{
    uint16_t message = (uint16_t)(uintptr_t)param;

    TEST_ASSERT(osQueueSend(&queue, &message, OS_WAIT_FOREVER));
    got = message;
}

static void feeder(void *param)
{
    (void)param;

    // the queue holds a single message, so we wait for the handler most of the time
    for(uint16_t i = 1; i <= 200; i++)
        TEST_ASSERT(osQueueSend(&queue, &i, OS_WAIT_FOREVER));

    done = 1;
}

static void woken(void *param)
{
    (void)param;

    while(!release)
        osSemaphoreTake(&semaphore, OS_WAIT_FOREVER);
}

#if OS_CFG_TIMERS
static void timed(void *param)
{
    mark((char)(uintptr_t)param);
}
#endif

OS_ISR(TIMER1_COMPA_vect)
{
    if(mode == 1) {
        // Nothing but the tick makes tasks of equal priority take turns: the
        // one we interrupted the last time is still the one running, unless
        // there was a tick in between.
        OsTick now = osTickCount();
        if(interrupted && now == interruptedAt) {
            if(osTaskCurrent() == interrupted)
                continued++;
            else
                replaced++;
        }

        interrupted = osTaskCurrent();
        interruptedAt = now;

        // preempts whoever is running, for a moment
        osSemaphoreGiveFromISR(&semaphore);
    } else if(mode == 2) {
        // a handler which receives, the sender waiting for a room goes on right away
        uint16_t message;
        if(osQueueReceiveFromISR(&queue, &message)) {
            if(message != fetched + 1)
                testFail(__LINE__);

            fetched = message;
        }
    }
}

static void mainTask(void *param)
{
    (void)param;

    // we are woken up right after the tick, so nothing below is disturbed by one
    osDelay(1);

    // priority is kept within the limits on both ends
    spawn(0, idle, NULL, 255);
    TEST_ASSERT(osTaskGetPriority(tasks[0]) == OS_PRIORITY_MAX);
    osTaskSetPriority(tasks[0], 0);
    TEST_ASSERT(osTaskGetPriority(tasks[0]) == OS_PRIORITY_MIN);
    osTaskSetPriority(tasks[0], 255);
    TEST_ASSERT(osTaskGetPriority(tasks[0]) == OS_PRIORITY_MAX);
    TEST_ASSERT(effective(0) == OS_PRIORITY_MAX);
    osTaskDelete(tasks[0]);

    // tasks which wake up with the same tick run in the order they went to sleep
    spawn(0, sleeper, (void*)'a', 20);
    spawn(1, sleeper, (void*)'b', 20);
    spawn(2, sleeper, (void*)'c', 20);
    osDelay(6);
    expect("abc");

#if OS_CFG_TIMERS
    // so do the timers which expire with the same tick
    static OsTimer timers[3];
    osTimerStart(&timers[0], 3, 0, timed, (void*)'x');
    osTimerStart(&timers[1], 3, 0, timed, (void*)'y');
    osTimerStart(&timers[2], 3, 0, timed, (void*)'z');
    osDelay(4);
    expect("xyz");
#endif

    // a deadline which is right now is not waited for: a timeout of zero ticks
    // would take a whole lap of the tick counter
    osDelay(1);
    done = 0;
    spawn(0, punctual, NULL, 20);
    TEST_ASSERT(done);

    // a task suspended while it waits gets a timeout, no matter how its previous wait ended
    osSemaphoreInit(&semaphore, 0, 1);
    done = 0;
    spawn(0, twice, NULL, 20);
    osSemaphoreGive(&semaphore);
    TEST_ASSERT(osTaskGetState(tasks[0]) == OS_TASK_BLOCKED);
    osTaskSuspend(tasks[0]);
    osTaskResume(tasks[0]);
    TEST_ASSERT(done);
    TEST_ASSERT(results[0] == true && results[1] == false);

    // only the owner unlocks a mutex
    spawn(0, holder, NULL, 20);
    TEST_ASSERT(mutex.owner == tasks[0]);
    osMutexUnlock(&mutex);
    TEST_ASSERT(mutex.owner == tasks[0]);
    TEST_ASSERT(!osMutexTryLock(&mutex, OS_NO_WAIT));
    osTaskResume(tasks[0]);
    TEST_ASSERT(mutex.owner == NULL);

#if OS_CFG_MUTEX_INHERITANCE
    // priority inherited from a mutex stays when the owner is given another one
    osSemaphoreInit(&gate, 0, 1);
    spawn(0, gated, NULL, 20);
    osTaskSetPriority(tasks[0], 1);
    spawn(1, waiter, NULL, 30);
    TEST_ASSERT(effective(0) == 30);

    osTaskSetPriority(tasks[0], 2);
    TEST_ASSERT(effective(0) == 30);
    TEST_ASSERT(osTaskGetPriority(tasks[0]) == 2);

    // unless it is even higher than the inherited one
    osTaskSetPriority(tasks[0], 40);
    TEST_ASSERT(effective(0) == 40);
    osTaskSetPriority(tasks[0], 2);
    TEST_ASSERT(effective(0) == 30);

    osSemaphoreGive(&gate);
    TEST_ASSERT(osTaskGetState(tasks[0]) == OS_TASK_READY && effective(0) == 2);
    TEST_ASSERT(osTaskGetState(tasks[1]) == OS_TASK_DEAD);
    TEST_ASSERT(mutex.owner == NULL);
    join(0);

#if OS_CFG_ROUND_ROBIN
    // the owner gets back to its own priority once the task which waited has given up
    done = 0;
    release = 0;
    spawn(0, busy, NULL, 1);
    while(mutex.owner != tasks[0])
        osDelay(1);

    spawn(1, impatient, NULL, 20);
    TEST_ASSERT(done);

    release = 1;
    join(0);
    TEST_ASSERT(mutex.owner == NULL);
#endif
#endif

    // a message goes to a more important receiver before the sender gets any further
    osQueueInit(&queue, queueBuffer, sizeof(uint16_t), 1);
    got = 0;
    spawn(0, receiver, NULL, 20);

    uint16_t message = 1234;
    TEST_ASSERT(osQueueSend(&queue, &message, OS_NO_WAIT));
    TEST_ASSERT(got == 1234);

    // and so does a room in the queue: a more important sender takes it before the receiver gets any further
    message = 1;
    TEST_ASSERT(osQueueSend(&queue, &message, OS_NO_WAIT));
    got = 0;
    spawn(0, sender, (void*)4321, 20);
    TEST_ASSERT(got == 0);

    TEST_ASSERT(osQueueReceive(&queue, &message, OS_NO_WAIT));
    TEST_ASSERT(message == 1 && got == 4321);
    TEST_ASSERT(osQueueReceive(&queue, &message, OS_NO_WAIT));
    TEST_ASSERT(message == 4321);

    // an interrupt handler on the other end of the queue
    done = 0;
    mode = 2;
    spawn(0, feeder, NULL, 20);
    testInterruptStart(3001);
    osDelay(100);
    testInterruptStop();
    mode = 0;

    TEST_ASSERT(done && fetched == 200);
    TEST_ASSERT(osQueueCount(&queue) == 0 && queue.waiters == NULL);

#if OS_CFG_AGING
    // Priority gained by aging is gone once the task waits for something: the
    // least important task of all gets its turn after a while, but it does
    // not get ahead of a more important one in the line for the semaphore.
    osSemaphoreInit(&semaphore, 0, 1);
    spawn(0, patient, (void*)'m', 3);
    while(osTaskGetState(tasks[0]) != OS_TASK_BLOCKED)
        osDelay(1);

    expect("m");

    release = 0;
    spawn(1, spin, NULL, 5);
    spawn(2, patient, (void*)'l', 2);
    osDelay(8 * OS_CFG_AGING_TICKS);
    expect("l");

    OS_CRITICAL {
        TEST_ASSERT(semaphore.waiters == tasks[0] && tasks[0]->next == tasks[2]);
        TEST_ASSERT(tasks[2]->priority == 2);
    }

    release = 1;
    osTaskDelete(tasks[0]);
    osTaskDelete(tasks[2]);
    join(1);
#endif

    // a task which got preempted by a more important one goes on once that one is done, its peers have to wait for the tick
    osSemaphoreInit(&semaphore, 0, 1);
    release = 0;
    spawn(0, spin, NULL, 2);
    spawn(1, spin, NULL, 2);
    spawn(2, woken, NULL, 20);

    mode = 1;
    testInterruptStart(5939);
    osDelay(300);
    testInterruptStop();
    mode = 0;

    testNumber("went on after being preempted", continued);
    testNumber("lost its turn", replaced);
    TEST_ASSERT(continued > 300);

#if OS_CFG_AGING
    // Aging makes an exception every now and then: both tasks gain a level
    // while the more important one runs, the one which gets preempted next
    // gives it back and finds itself behind the other one.
    TEST_ASSERT(replaced < continued / 20);
#else
    TEST_ASSERT(replaced == 0);
#endif

    release = 1;
    osSemaphoreGive(&semaphore);
    join(0);
    join(1);
    join(2);

#ifdef __OPTIMIZE__
    // nobody switches to a task which is not more important, not even to find out it should not have
    testCyclesStart();
    osSemaphoreInit(&semaphore, 0, 1);
    release = 0;

    uint16_t alone = 0xffff;
    uint16_t peer = 0xffff;
    for(uint8_t pass = 0; pass < 2; pass++) {
        for(uint8_t i = 0; i < 100; i++) {
            uint16_t before = testCycles();
            osSemaphoreGive(&semaphore);
            osSemaphoreTake(&semaphore, OS_NO_WAIT);
            uint16_t taken = testCycles() - before;

            if(pass == 0 && taken < alone)
                alone = taken;

            if(pass == 1 && taken < peer)
                peer = taken;
        }

        // the second time with a task as important as we are waiting for its turn
        if(pass == 0)
            spawn(0, spin, NULL, 10);
    }

    testNumber("semaphore give + take", alone);
    testNumber("semaphore give + take, equal task ready", peer);
    TEST_ASSERT(peer == alone);

    release = 1;
    join(0);
#endif

    // pool: every block once, nothing more than there is, what comes back is used again
    memset(poolMemory, 0xee, sizeof(poolMemory));
    osPoolInit(&pool, poolMemory + 1, 6, 4);

    uint8_t *blocks[4];
    for(uint8_t i = 0; i < 4; i++) {
        blocks[i] = osPoolAlloc(&pool);
        TEST_ASSERT(blocks[i] >= poolMemory + 1 && blocks[i] <= poolMemory + 1 + 3 * 6);
        TEST_ASSERT((blocks[i] - (poolMemory + 1)) % 6 == 0);

        for(uint8_t j = 0; j < i; j++)
            TEST_ASSERT(blocks[i] != blocks[j]);

        memset(blocks[i], i, 6);
    }

    TEST_ASSERT(osPoolAlloc(&pool) == NULL);

    // blocks are whole and nothing has been written next to them
    for(uint8_t i = 0; i < 4; i++) {
        for(uint8_t j = 0; j < 6; j++)
            TEST_ASSERT(blocks[i][j] == i);
    }

    TEST_ASSERT(poolMemory[0] == 0xee && poolMemory[sizeof(poolMemory) - 1] == 0xee);

    osPoolFree(&pool, blocks[1]);
    osPoolFree(&pool, blocks[3]);

    // releasing nothing (what osPoolAlloc returns once the pool is empty) is
    // as harmless as free(NULL) is. Nothing is written to where it points:
    // registers are located there, and the one the compiler counts on being
    // zero is right where a pointer to the next free block would end up.
    osPoolFree(&pool, NULL);

    uint8_t zero;
    __asm__ volatile ("mov %0, r1\n\tclr r1" : "=r" (zero));
    TEST_ASSERT(zero == 0);

    TEST_ASSERT(osPoolAlloc(&pool) == blocks[3]);
    TEST_ASSERT(osPoolAlloc(&pool) == blocks[1]);
    TEST_ASSERT(osPoolAlloc(&pool) == NULL);

    // interrupt handlers are free to use it, which is what a critical section stands for here
    osPoolFree(&pool, blocks[0]);
    OS_CRITICAL {
        TEST_ASSERT(osPoolAlloc(&pool) == blocks[0]);
    }

#if OS_CFG_DYNAMIC
    // memory too small to be a task: nothing is created and nothing is lost
    void *probe = osMalloc(16);
    TEST_ASSERT(probe != NULL);
    osFree(probe);

    TEST_ASSERT(osTaskCreateDynamic(idle, NULL, OS_STACK_MIN - 1, 1) == NULL);

    void *again = osMalloc(16);
    TEST_ASSERT(again == probe);
    osFree(again);
#endif

    testPass();
}

int main(void)
{
    osInit();

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
