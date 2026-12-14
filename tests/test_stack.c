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

// Stack overflows which leave the last byte of the stack as it was: a frame
// bigger than the stack, and registers of a task which do not fit anymore.

// VARIANT: noaging -DOS_CFG_AGING=0

#include <string.h>
#include "test.h"

#define GUARD 128

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];

// whatever is located below a stack gets damaged once the stack overflows:
// this is what the guard is for, it is where the damage is looked for as well
static struct {
    uint8_t guard[GUARD];
    uint8_t memory[OS_TASK_MEMORY(TEST_STACK)];
} below[2];

static volatile uint8_t detected[2];
static volatile uint8_t damaged[2];
static volatile uint8_t finished = 0;

// number of bytes written below the stack
static uint8_t written(uint8_t index)
{
    uint8_t bytes = 0;

    for(uint8_t i = 0; i < GUARD; i++) {
        if(below[index].guard[i] != 0x5a)
            bytes++;
    }

    return bytes;
}

static void overflow(OsTask *task)
{
    for(uint8_t i = 0; i < 2; i++) {
        // (the task is known by its memory, it runs before whoever has created it gets to know it)
        if(task->stack != below[i].memory)
            continue;

        // has anything been written below the stack by the time we got to know?
        if(!detected[i] && written(i))
            damaged[i] = 1;

        detected[i] = 1;

        // the task is not going to do any more harm
        if(task == osTaskCurrent())
            osTaskSuspend(NULL);

        return;
    }

    TEST_ASSERT(0);
}

// A buffer which is bigger than the stack, the most common overflow there is.
// Hardly any of it is used (a short text in a long line), so the last byte of
// the stack stays as it was: the stack pointer has jumped over it.
static void sloppy(void *param)
{
    (void)param;

    volatile char line[TEST_STACK + 16];
    line[sizeof(line) - 1] = 0;

    // somebody else gets the processor while we are in the middle of it
    osDelay(2);

    // not that it should get that far
    line[0] = 'x';
    finished = 1;
}

// takes the given number of bytes of its stack and gives the processor away
static void greedy(void *param)
{
    volatile uint8_t pad[(uint16_t)(uintptr_t)param];

    pad[0] = 1;
    pad[sizeof(pad) - 1] = 1;

    osDelay(2);
    finished = 1;
}

static void mainTask(void *param)
{
    (void)param;

    testStackOverflow = overflow;
    memset(below[0].guard, 0x5a, GUARD);
    memset(below[1].guard, 0x5a, GUARD);

    // the buffer. Known after the fact, as always: the address osDelay returns
    // to is the first thing written below the stack. But it is known.
    osTaskCreate(sloppy, NULL, below[0].memory, sizeof(below[0].memory), 20);
    osDelay(10);

    testNumber("big frame: detected", detected[0]);
    testNumber("big frame: bytes written below the stack", written(0));
    TEST_ASSERT(detected[0]);
    TEST_ASSERT(!finished);

    // the registers. What is left of the stack by a task which takes a byte of it?
    OsTask *task = osTaskCreate(greedy, (void*)1, below[1].memory, sizeof(below[1].memory), 20);
    osDelay(4);
    TEST_ASSERT(finished && !detected[1]);

    uint16_t left = osTaskStackFree(task);
    testNumber("stack left by a task which waits", left);
    TEST_ASSERT(left > 16 && left < TEST_STACK - OS_CONTEXT_SIZE);

    // One byte more at a time, from a few bytes to spare to a few bytes too
    // few. As long as there is room nothing is reported and nothing is written
    // below the stack, not a single byte.
    int8_t tightest = 0;

    for(int8_t spare = 16; spare >= -4 && !detected[1]; spare--) {
        finished = 0;
        task = osTaskCreate(greedy, (void*)(uintptr_t)(1 + left - spare), below[1].memory, sizeof(below[1].memory), 20);
        osDelay(4);

        if(!detected[1]) {
            TEST_ASSERT(finished);
            TEST_ASSERT(osTaskStackFree(task) == (uint16_t)spare);
            TEST_ASSERT(written(1) == 0);

            tightest = spare;
        }
    }

    // once there is no room it is known before the registers are saved. A stack
    // which has room for them and nothing else is not waited for: the limit is
    // a few bytes earlier, depending on how the compiler gets to the switch
    // (the address it returns to and the registers it keeps on the stack by then).
    testNumber("no room for the registers: detected", detected[1]);
    testNumber("no room for the registers: memory below the stack damaged by then", damaged[1]);
    testNumber("bytes to spare of the tightest stack which is let be", tightest);

    TEST_ASSERT(detected[1]);
    TEST_ASSERT(!finished);
    TEST_ASSERT(tightest >= 1 && tightest < 12);

#ifdef __OPTIMIZE__
    // (the hook runs on the very same stack: without optimization the one of
    // this test needs more than what is left, which is where the damage comes from)
    TEST_ASSERT(!damaged[1]);
#endif

    testPass();
}

int main(void)
{
    osInit();

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
