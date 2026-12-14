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

// Dynamic tasks: memory of the ones which are gone is released by the idle
// task, which can be interrupted at any point of it by a task creating
// another one. The interrupt arrives a little later every time here, so it
// meets the idle task everywhere: none of it is allowed to hurt.

// FLAGS: -DOS_CFG_IDLE_SLEEP=0

#include "test.h"

#define PHASES 200

#define FIRST 200
#define LAST 1800
#define STEP 3

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];

static OsSemaphore semaphore;
static void *blocks[80];

static volatile uint16_t finished = 0;

// survives a reset, which is where a jump to nowhere might end up
static uint16_t boots __attribute__ ((section(".noinit")));

OS_ISR(TIMER1_COMPA_vect)
{
    osSemaphoreGiveFromISR(&semaphore);
}

static void job(void *param)
{
    (void)param;

    OS_CRITICAL {
        finished++;
    }
}

// the first dynamic task of an application is what tells the idle task that
// there is something to release from now on. It is created by a task which
// has been woken up by an interrupt, while the idle task was going around its
// loop: the idle task carries on from where it has been interrupted. Done
// over and over again, each time as if there has been no dynamic task before.
static void firstTask(void)
{
    for(uint16_t phase = 0; phase < PHASES; phase++) {
        // we are woken up right after the tick, the next one is a long way off
        osDelay(1);

        OS_CRITICAL {
            osTaskReaper = NULL;
        }

        // everybody is asleep until the interrupt arrives, so it is the idle task which gets interrupted
        testInterruptStart(4000 + phase);
        osSemaphoreTake(&semaphore, OS_WAIT_FOREVER);
        testInterruptStop();

        TEST_ASSERT(osTaskCreateDynamic(job, NULL, TEST_STACK, 1) != NULL);

        // it runs once we are asleep, then the idle task carries on and releases it
        osDelay(5);
        TEST_ASSERT(finished == phase + 1);
    }
}

// memory of a dynamic task which is gone is there for the next one, no matter
// when it is asked for: the heap has a room for a single task here, the task
// which used it is dead and another one is created by a task woken up by an
// interrupt. So it finds the idle task at every step of releasing that memory.
static void nextTask(void)
{
    // fill the heap with blocks of the size a task takes, then make a room for one of them
    uint8_t count = 0;
    while(count < sizeof(blocks) / sizeof(blocks[0]) && (blocks[count] = osMalloc(OS_TASK_MEMORY(TEST_STACK))) != NULL)
        count++;

    testNumber("blocks", count);
    TEST_ASSERT(count > 2 && count < sizeof(blocks) / sizeof(blocks[0]));
    osFree(blocks[--count]);

    uint16_t trials = 0;
    uint16_t alive = 0;
    uint16_t refused = 0;
    uint16_t firstRefused = 0;
    uint16_t lastRefused = 0;

    for(uint16_t counts = FIRST; counts <= LAST; counts += STEP) {
        // less important than we are, it does not run until it is resumed and we wait
        OsTask *first = osTaskCreateDynamic(job, NULL, TEST_STACK, 1);
        TEST_ASSERT(first != NULL);
        osTaskSuspend(first);

        // we are woken up right after the tick, the next one is a long way off
        osDelay(1);

        // the task runs and leaves, the idle task finds it dead and the interrupt gets in the way
        osTaskResume(first);
        testInterruptStart(counts);
        osSemaphoreTake(&semaphore, OS_WAIT_FOREVER);
        testInterruptStop();

        // (the handle is good for reading as long as nobody took that memory)
        uint8_t dead = osTaskGetState(first) == OS_TASK_DEAD;
        OsTask *second = osTaskCreateDynamic(job, NULL, TEST_STACK, 1);

        trials++;
        if(!dead) {
            // too early, the first one is still there: no room for another one indeed
            TEST_ASSERT(second == NULL);
            alive++;
        } else if(!second) {
            // gone, but its memory is nowhere to be found
            if(!refused)
                firstRefused = counts;

            lastRefused = counts;
            refused++;
        }

        // both are gone and so is their memory
        osDelay(2);
    }

    testNumber("trials", trials);
    testNumber("first task still alive", alive);
    testNumber("refused with the first task dead", refused);
    testNumber("first refused at", firstRefused);
    testNumber("last refused at", lastRefused);

    TEST_ASSERT(alive > 0 && alive < trials);
    TEST_ASSERT(refused == 0);
}

static void mainTask(void *param)
{
    (void)param;

    firstTask();
    nextTask();

    // over: whoever starts us again (the reset button of the real thing) starts from scratch
    boots = 0;
    testPass();
}

int main(void)
{
    // started again before it was over: somebody jumped to the reset vector
    if(boots == 0xb007) {
        boots = 0;
        testFail(0);
    }

    boots = 0xb007;

    osInit();
    osSemaphoreInit(&semaphore, 0, 1);

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
