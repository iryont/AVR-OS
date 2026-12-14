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

// Suspension: a task which gets suspended and resumed in the middle of
// something carries on as if nothing happened.

// VARIANT: noaging -DOS_CFG_AGING=0
// VARIANT: minimal -DOS_CFG_AGING=0 -DOS_CFG_MUTEX_INHERITANCE=0 -DOS_CFG_STACK_CHECK=0 -DOS_CFG_DYNAMIC=0 -DOS_CFG_TIMERS=0
// VARIANT: tick32 -DOS_CFG_TICK_32BIT=1
// VARIANT: overflow -DOS_CFG_TICK_START=65400

#include "test.h"

#define PERIOD 100

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];
static uint8_t memory[OS_TASK_MEMORY(TEST_STACK)];
static OsTask *task;

static OsSemaphore semaphore;
static OsMutex mutex;
static OsEvent event;
static OsQueue queue;
static uint8_t queueBuffer[OS_QUEUE_MEMORY(sizeof(uint8_t), 1)];

// woken up, suspended before it got to run

static volatile uint8_t result = 0xff;
static volatile uint8_t finished = 0;
static volatile uint8_t message = 0;

// number of things which got lost on the way
static uint8_t lost = 0;

static void expect(uint8_t kept)
{
    if(!kept)
        lost++;
}

static void done(uint8_t value)
{
    result = value;
    finished = 1;

    // stays around, a task which leaves gives its mutexes back
    while(1)
        osTaskSuspend(NULL);
}

static void taker(void *param)
{
    (void)param;
    done(osSemaphoreTake(&semaphore, 100));
}

static void locker(void *param)
{
    (void)param;
    done(osMutexTryLock(&mutex, 100));
}

static void receiver(void *param)
{
    (void)param;

    uint8_t received = 0;
    uint8_t taken = osQueueReceive(&queue, &received, 100);

    message = received;
    done(taken);
}

static void sender(void *param)
{
    (void)param;

    uint8_t sent = 'B';
    done(osQueueSend(&queue, &sent, 100));
}

static void listener(void *param)
{
    (void)param;
    done(osEventWait(&event, 0x01, OS_EVENT_ANY, 100));
}

// the task is less important than we are: it waits, we wake it up and it
// stays ready until we let it run
static void start(void (*function)(void*))
{
    result = 0xff;
    finished = 0;

    task = osTaskCreate(function, NULL, memory, sizeof(memory), 5);
    TEST_ASSERT(task != NULL);

    osDelay(1);
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_BLOCKED);
}

static void suspendAndResume(void)
{
    // woken up, did not run yet
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_READY);
    TEST_ASSERT(!finished);

    osTaskSuspend(task);
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_SUSPENDED);
    osTaskResume(task);

    osDelay(1);
    TEST_ASSERT(finished);
}

// a task which has been given what it was waiting for, but did not run yet,
// gets suspended and resumed: what it has been given must not be lost.
//
// whoever wakes a task up does its job first (the semaphore is taken, the
// mutex has a new owner, the message is copied, the flags are cleared), so
// the task has to find that out once it runs, suspended in between or not.
static void woken(void)
{
    // semaphore: given once, so either the task has it or it is still there
    osSemaphoreInit(&semaphore, 0, 1);
    start(taker);
    osSemaphoreGive(&semaphore);
    TEST_ASSERT(osSemaphoreCount(&semaphore) == 0);
    suspendAndResume();

    testNumber("semaphore taken", result);
    testNumber("semaphore count", osSemaphoreCount(&semaphore));
    expect(result == true || osSemaphoreCount(&semaphore) == 1);
    osTaskDelete(task);

    // mutex: the task either knows the mutex belongs to it or it does not own it
    osMutexLock(&mutex);
    start(locker);
    osMutexUnlock(&mutex);
    TEST_ASSERT(mutex.owner == task);
    suspendAndResume();

    testNumber("mutex locked", result);
    testNumber("mutex owned", mutex.owner == task);
    expect(result == (mutex.owner == task));
    osTaskDelete(task);
    osMutexInit(&mutex);

    // message for a task which waits for it goes straight to the task
    osQueueInit(&queue, queueBuffer, sizeof(uint8_t), 1);
    start(receiver);
    uint8_t byte = 'A';
    TEST_ASSERT(osQueueSend(&queue, &byte, OS_NO_WAIT));
    TEST_ASSERT(osQueueCount(&queue) == 0);
    suspendAndResume();

    testNumber("message received", result);
    testNumber("messages left", osQueueCount(&queue));
    expect(result == true || osQueueCount(&queue) == 1);
    expect(result == false || message == 'A');
    osTaskDelete(task);

    // message of a task which waits for a room is taken by the receiver
    TEST_ASSERT(osQueueSend(&queue, &byte, OS_NO_WAIT));
    start(sender);
    TEST_ASSERT(osQueueReceive(&queue, &byte, OS_NO_WAIT) && byte == 'A');
    TEST_ASSERT(osQueueCount(&queue) == 1);
    suspendAndResume();

    testNumber("message sent", result);
    testNumber("messages queued", osQueueCount(&queue));
    expect(result == osQueueCount(&queue));
    osTaskDelete(task);

    // flags the task has been waiting for are cleared once it gets them
    start(listener);
    osEventSet(&event, 0x01);
    TEST_ASSERT(osEventGet(&event) == 0);
    suspendAndResume();

    testNumber("flags received", result);
    testNumber("flags left", osEventGet(&event));
    expect(result == 0x01 || osEventGet(&event) == 0x01);
    osTaskDelete(task);

    // a task which is still waiting does not get anything, as before
    start(taker);
    osTaskSuspend(task);
    osSemaphoreGive(&semaphore);
    osTaskResume(task);
    osDelay(1);
    TEST_ASSERT(finished && result == false);
    TEST_ASSERT(osSemaphoreCount(&semaphore) == 1);
    osTaskDelete(task);

    testNumber("lost", lost);
    TEST_ASSERT(lost == 0);
}

// suspended while it waits for a mutex

static volatile uint8_t inside = 0;
static volatile uint8_t owned = 0xff;
static volatile uint8_t both = 0;

static void visitor(void *param)
{
    (void)param;

    osMutexLock(&mutex);

    // nobody else is here as long as the mutex is ours
    owned = mutex.owner == osTaskCurrent();
    if(inside)
        both = 1;

    inside++;
    osDelay(2);
    inside--;

    osMutexUnlock(&mutex);
}

// osMutexLock waits as long as it takes: whoever is past it owns the mutex,
// also when the task has been suspended and resumed while it was waiting.
static void waiting(void)
{
    // we are woken up right after the tick
    osDelay(1);

    osMutexLock(&mutex);
    inside++;

    // less important than we are, it waits for the mutex
    task = osTaskCreate(visitor, NULL, memory, sizeof(memory), 5);
    osDelay(1);
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_BLOCKED);
    TEST_ASSERT(mutex.waiters == task);

    // stopped for a while, the mutex is still ours once it is back
    osTaskSuspend(task);
    osDelay(1);
    osTaskResume(task);
    osDelay(1);

    testNumber("owner past the lock", owned);
    testNumber("both inside", both);

    TEST_ASSERT(mutex.owner == osTaskCurrent());
    TEST_ASSERT(!both);
    TEST_ASSERT(owned == 0xff);

    // it gets the mutex once we are done with it
    inside--;
    osMutexUnlock(&mutex);
    osDelay(5);

    TEST_ASSERT(owned == 1);
    TEST_ASSERT(!both);
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_DEAD);
    TEST_ASSERT(mutex.owner == NULL && mutex.waiters == NULL);
}

// suspended while it sleeps until its time comes

static volatile uint16_t rounds = 0;

static uint16_t count(void)
{
    uint16_t value;

    OS_CRITICAL {
        value = rounds;
    }

    return value;
}

static void periodic(void *param)
{
    (void)param;

    OsTick wake = osTickCount();

    while(1) {
        osDelayUntil(&wake, PERIOD);

        OS_CRITICAL {
            rounds++;
        }
    }
}

// a periodic task which gets suspended and resumed while it sleeps stays a
// periodic task: it does its job once per period, not all the time.
static void sleeping(void)
{
    // we are woken up right after the tick, the task starts with the same one
    osDelay(1);
    task = osTaskCreate(periodic, NULL, memory, sizeof(memory), 5);
    osDelay(1);

    // two periods and a half later
    osDelay(250);
    TEST_ASSERT(count() == 2);
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_BLOCKED);

    // it sleeps for another 50 ticks: stopped for a while, back long before it is due
    osTaskSuspend(task);
    osDelay(10);
    osTaskResume(task);
    osDelay(5);

    // resumed too early it either goes back to sleep or does its job once, ahead of time
    testNumber("rounds right after resume", count() - 2);
    TEST_ASSERT(count() - 2 <= 1);

    // 600 ticks since it has started: rounds at 300, 400 and 500 on top of the two above
    osDelay(330);
    testNumber("rounds after 6 periods", count());
    TEST_ASSERT(count() >= 5 && count() <= 6);

    // a task which has been away for too long is late: it does not wait
    // for what is gone, it makes up for it and carries on as before
    osTaskSuspend(task);
    osDelay(250);
    osTaskResume(task);
    osDelay(5);

    uint16_t before = count();
    testNumber("rounds after being away", before);
    TEST_ASSERT(before >= 8 && before <= 9);

    osDelay(200);
    TEST_ASSERT(count() == before + 2);
}

static void mainTask(void *param)
{
    (void)param;

    woken();
    waiting();
    sleeping();

    testPass();
}

int main(void)
{
    osInit();

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
