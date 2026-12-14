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

// test_stress with a task which suspends, resumes and changes the priority
// of everybody else at random, no matter what they are doing: running, ready,
// waiting for a mutex, a semaphore, a message, a room in the queue, an event
// or just sleeping. Nothing is allowed to get lost on the way: every semaphore
// given is taken once, every message sent is received once and in order, two
// tasks never own the mutex at the same time and nobody is stuck in the end.

// FLAGS: -DOS_CFG_TICK_HZ=10000
// VARIANT: noaging -DOS_CFG_AGING=0
// VARIANT: norobin -DOS_CFG_ROUND_ROBIN=0
// VARIANT: minimal -DOS_CFG_AGING=0 -DOS_CFG_MUTEX_INHERITANCE=0 -DOS_CFG_STACK_CHECK=0 -DOS_CFG_DYNAMIC=0 -DOS_CFG_TIMERS=0
// VARIANT: overflow -DOS_CFG_TICK_START=60000
// TIMEOUT: 600

#include <string.h>
#include "test.h"

#define DURATION 30000
#define VICTIMS 9

typedef struct {
    uint8_t sender;
    uint16_t number;
} Message;

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];
static uint8_t memoryVictim[VICTIMS][OS_TASK_MEMORY(TEST_STACK)];
static uint8_t memoryChaos[OS_TASK_MEMORY(TEST_STACK)];

// producers 0-1, consumer 2, workers 3-5, handler 6, listener 7, periodic 8
static OsTask *victims[VICTIMS];

static OsQueue queue;
static uint8_t queueBuffer[OS_QUEUE_MEMORY(sizeof(Message), 4)];

static OsMutex mutex;
static OsSemaphore semaphore;
static OsEvent event;

static volatile uint8_t running = 1;

static volatile uint16_t sent[2];
static volatile uint16_t received[2];
static volatile uint16_t timeouts = 0;

static volatile uint32_t first = 0;
static volatile uint32_t second = 0;
static volatile uint16_t locked[3];
static volatile uint16_t gaveUp = 0;

static volatile uint16_t given = 0;
static volatile uint16_t taken = 0;
static volatile uint16_t flagged = 0;
static volatile uint16_t listened = 0;

static volatile uint16_t rounds = 0;
static volatile uint16_t suspensions = 0;

static void producer(void *param)
{
    uint8_t id = (uint8_t)(uintptr_t)param;

    while(running) {
        Message message = { id, sent[id] };

        // the queue is full most of the time. A message which did not make
        // it is sent once again, so it must not be there already.
        if(osQueueSend(&queue, &message, 50))
            sent[id]++;
        else
            timeouts++;

        if(sent[id] % 64 == 0)
            osDelay(1 + id);
    }
}

static void consumer(void *param)
{
    (void)param;

    while(1) {
        Message message;
        if(!osQueueReceive(&queue, &message, 100)) {
            // (a task which has been suspended stops waiting, which says nothing about the queue)
            if(!running && !osQueueCount(&queue) && osTaskGetState(victims[0]) == OS_TASK_DEAD && osTaskGetState(victims[1]) == OS_TASK_DEAD)
                break;

            continue;
        }

        // nothing is lost, nothing comes twice, nothing comes out of order
        TEST_ASSERT(message.sender < 2);
        TEST_ASSERT(message.number == received[message.sender]);
        received[message.sender]++;

        if(message.number % 128 == 0)
            osDelay(3);
    }
}

static void worker(void *param)
{
    uint8_t id = (uint8_t)(uintptr_t)param;
    uint16_t seed = 12345 + id;

    while(running) {
        seed = seed * 25173 + 13849;

        // the most important worker is not that patient
        if(id == 2) {
            if(!osMutexTryLock(&mutex, 2)) {
                gaveUp++;
                osDelay(1);
                continue;
            }
        } else {
            osMutexLock(&mutex);
        }

        // both numbers are equal whenever the mutex is ours
        TEST_ASSERT(mutex.owner == osTaskCurrent());
        TEST_ASSERT(first == second);
        first++;

        switch((seed >> 8) % 4) {
            case 0:
                osYield();
                break;

            case 1:
                osDelay(1);
                break;

            case 2:
                testWork(1);
                break;

            default:
                break;
        }

        second++;
        TEST_ASSERT(first == second);
        locked[id]++;

        osMutexUnlock(&mutex);

        if((seed >> 12) % 4 == 0)
            osDelay(id + 1);
    }
}

OS_ISR(TIMER1_COMPA_vect)
{
    // a semaphore which is full does not take any more
    if(osSemaphoreCount(&semaphore) < 255)
        given++;

    osSemaphoreGiveFromISR(&semaphore);

    if(given % 3 == 0) {
        flagged++;
        osEventSetFromISR(&event, (flagged & 1) ? 0x01 : 0x02);
    }
}

static void handler(void *param)
{
    (void)param;

    while(1) {
        // (a task which has been suspended stops waiting, which says nothing about the semaphore)
        if(osSemaphoreTake(&semaphore, 100))
            taken++;
        else if(!running && !osSemaphoreCount(&semaphore))
            break;
    }
}

static void listener(void *param)
{
    (void)param;

    while(1) {
        uint8_t flags = osEventWait(&event, 0x03, OS_EVENT_ALL, 100);
        if(flags) {
            TEST_ASSERT(flags == 0x03);
            listened++;
        } else if(!running) {
            break;
        }
    }
}

static void periodic(void *param)
{
    (void)param;

    OsTick wake = osTickCount();

    while(running) {
        osDelayUntil(&wake, 20);
        rounds++;
    }
}

// makes sure nobody gets too comfortable
static void chaos(void *param)
{
    (void)param;

    uint16_t seed = 4711;
    uint16_t suspended = 0;

    while(running) {
        seed = seed * 25173 + 13849;
        uint8_t choice = seed >> 8;
        uint8_t victim = choice % VICTIMS;

        switch((seed >> 4) % 4) {
            case 0:
                osTaskSetPriority(victims[victim], 1 + (choice >> 3) % 8);
                break;

            case 1:
            case 2:
                if(suspended & (1 << victim)) {
                    osTaskResume(victims[victim]);
                } else {
                    osTaskSuspend(victims[victim]);
                    suspensions++;
                }

                suspended ^= 1 << victim;
                break;

            default:
                // the one which has been away for the longest time is back
                for(uint8_t i = 0; i < VICTIMS; i++) {
                    if(suspended & (1 << i)) {
                        osTaskResume(victims[i]);
                        suspended &= ~(1 << i);
                        break;
                    }
                }
                break;
        }

        osDelay(1 + (seed >> 12) % 3);
    }

    for(uint8_t i = 0; i < VICTIMS; i++)
        osTaskResume(victims[i]);
}

static OsTask *spawn(uint8_t id, void (*function)(void*), void *param, uint8_t priority)
{
    victims[id] = osTaskCreate(function, param, memoryVictim[id], sizeof(memoryVictim[id]), priority);
    TEST_ASSERT(victims[id] != NULL);

    return victims[id];
}

static void mainTask(void *param)
{
    (void)param;

    osQueueInit(&queue, queueBuffer, sizeof(Message), 4);
    osSemaphoreInit(&semaphore, 0, 255);

    spawn(0, producer, (void*)0, 3);
    spawn(1, producer, (void*)1, 4);
    spawn(2, consumer, NULL, 5);
    spawn(3, worker, (void*)0, 2);
    spawn(4, worker, (void*)1, 3);
    spawn(5, worker, (void*)2, 6);
    spawn(6, handler, NULL, 8);
    spawn(7, listener, NULL, 7);
    spawn(8, periodic, NULL, 4);

    OsTask *taskChaos = osTaskCreate(chaos, NULL, memoryChaos, sizeof(memoryChaos), 9);
    TEST_ASSERT(taskChaos != NULL);

    osDelay(1);

    // a prime number of cycles, so it drifts against the tick all the time
    testInterruptStart(5003);
    osDelay(DURATION);
    testInterruptStop();

    // time to go home
    running = 0;

    while(osTaskGetState(taskChaos) != OS_TASK_DEAD)
        osDelay(10);

    // nobody is stuck: 30000 ticks are more than enough for whatever they were doing
    OsTick deadline = osTickCount() + 30000;
    for(uint8_t i = 0; i < VICTIMS; i++) {
        while(osTaskGetState(victims[i]) != OS_TASK_DEAD) {
            if((OsTick)(deadline - osTickCount()) > 30000) {
                testNumber("stuck", i);
                testNumber("state", osTaskGetState(victims[i]));
                testFail(0);
            }

            osDelay(10);
        }
    }

    testNumber("suspensions", suspensions);
    testNumber("sent", (uint32_t)sent[0] + sent[1]);
    testNumber("received", (uint32_t)received[0] + received[1]);
    testNumber("send timeouts", timeouts);
    testNumber("locked", first);
    testNumber("lock timeouts", gaveUp);
    testNumber("given", given);
    testNumber("taken", taken);
    testNumber("flagged", flagged);
    testNumber("listened", listened);
    testNumber("rounds", rounds);

    TEST_ASSERT(suspensions > 1000);

    // queue
    TEST_ASSERT(received[0] == sent[0] && received[1] == sent[1]);
    TEST_ASSERT(osQueueCount(&queue) == 0 && queue.waiters == NULL);

    // mutex
    TEST_ASSERT(first == second);
    TEST_ASSERT(first == (uint32_t)locked[0] + locked[1] + locked[2]);
    TEST_ASSERT(mutex.owner == NULL && mutex.waiters == NULL);

    // semaphore
    TEST_ASSERT(taken == given);
    TEST_ASSERT(osSemaphoreCount(&semaphore) == 0 && semaphore.waiters == NULL);

    // flags are not counted: whoever is too slow to take them finds them set, not set twice
    TEST_ASSERT(listened <= flagged / 2);

    // a task with a period of 20 ticks does its job once per period: what it
    // has missed while it was away it makes up for, but it does not do more
    // (and it does not make up for what it has missed right before the end)
    TEST_ASSERT(rounds >= DURATION / 20 - 100 && rounds <= DURATION / 20 + 20);

    testPass();
}

int main(void)
{
    osInit();

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
