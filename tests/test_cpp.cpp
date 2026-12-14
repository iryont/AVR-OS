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

// the system used from C++: everything an application touches has to compile
// as C++ (headers, macros, objects which are ready to use when filled with
// zeros) and tasks, handlers and timers written in C++ have to work. Nothing
// newer than C++98 is used, which is what the oldest compilers speak by default.

#include "test.h"

namespace {

uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];
uint8_t memoryWorker[OS_TASK_MEMORY(TEST_STACK)];

// objects which are ready to use as they are
OsMutex mutex;
OsEvent event;
OsTimer timer;

OsSemaphore semaphore;
OsQueue queue;
uint8_t queueMemory[OS_QUEUE_MEMORY(sizeof(uint16_t), 4)];

OsPool pool;
uint8_t poolMemory[OS_POOL_MEMORY(8, 4)];

volatile uint16_t fired = 0;
volatile uint8_t ticked = 0;

class Counter {
public:
    explicit Counter(uint16_t start) : value(start) {}

    void add(uint16_t amount)
    {
        OS_CRITICAL {
            value += amount;
        }
    }

    uint16_t get() const { return value; }

private:
    volatile uint16_t value;
};

Counter counter(100);

void worker(void *param)
{
    Counter *shared = static_cast<Counter*>(param);

    while(true) {
        uint16_t number;
        if(!osQueueReceive(&queue, &number, OS_MS(50)))
            break;

        osMutexLock(&mutex);
        shared->add(number);
        osMutexUnlock(&mutex);

        osEventSet(&event, 0x01);
    }
}

void tick(void *param)
{
    ticked += *static_cast<uint8_t*>(param);
}

void mainTask(void *)
{
    // constructors of static objects have been called before main
    TEST_ASSERT(counter.get() == 100);

    OsTask *task = osTaskCreate(worker, &counter, memoryWorker, sizeof(memoryWorker), 20);
    TEST_ASSERT(task != NULL);

    for(uint16_t i = 1; i <= 10; i++) {
        TEST_ASSERT(osQueueSend(&queue, &i, OS_NO_WAIT));
        TEST_ASSERT(osEventWait(&event, 0x01, OS_EVENT_ANY, OS_MS(10)) == 0x01);
    }

    TEST_ASSERT(counter.get() == 155);

    // interrupt handler
    testInterruptStart(4001);
    for(uint8_t i = 0; i < 20; i++)
        TEST_ASSERT(osSemaphoreTake(&semaphore, OS_MS(10)));

    testInterruptStop();
    TEST_ASSERT(fired >= 20);

    // timer
    static uint8_t step = 3;
    osTimerStart(&timer, 2, 2, tick, &step);
    osDelay(9);
    osTimerStop(&timer);
    TEST_ASSERT(ticked == 12);

    // pool
    void *blocks[4];
    for(uint8_t i = 0; i < 4; i++) {
        blocks[i] = osPoolAlloc(&pool);
        TEST_ASSERT(blocks[i] != NULL);
    }

    TEST_ASSERT(osPoolAlloc(&pool) == NULL);
    osPoolFree(&pool, blocks[2]);
    TEST_ASSERT(osPoolAlloc(&pool) == blocks[2]);

#if OS_CFG_DYNAMIC
    OsMutex *dynamic = osMutexCreate();
    TEST_ASSERT(dynamic != NULL);
    TEST_ASSERT(osMutexTryLock(dynamic, OS_NO_WAIT));
    osMutexUnlock(dynamic);
    osMutexDestroy(dynamic);
#endif

    // the worker left on its own once the queue stayed empty
    osDelay(OS_MS(60));
    TEST_ASSERT(osTaskGetState(task) == OS_TASK_DEAD);

    testPass();
}

}

OS_ISR(TIMER1_COMPA_vect)
{
    fired = fired + 1;
    osSemaphoreGiveFromISR(&semaphore);
}

int main()
{
    osInit();

    osSemaphoreInit(&semaphore, 0, 1);
    osQueueInit(&queue, queueMemory, sizeof(uint16_t), 4);
    osPoolInit(&pool, poolMemory, 8, 4);

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
