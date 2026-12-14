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

// OS_MS: milliseconds to ticks, rounded up, wherever a number is expected.
// More of them than a timeout can take have to be refused by the compiler.

// FLAGS: -DOS_CFG_TICK_HZ=100 -DOS_CFG_TICK_TIMER=1
// VARIANT: tick32 -DOS_CFG_TICK_32BIT=1
// VARIANT: longest -DTEST_MS=655340
// REFUSED: toolong -DTEST_MS=655341
// REFUSED: wrapped -DTEST_MS=700000
// VARIANT: longest32 -DOS_CFG_TICK_32BIT=1 -DTEST_MS=42949672940
// REFUSED: toolong32 -DOS_CFG_TICK_32BIT=1 -DTEST_MS=42949672941

#include "test.h"

static uint8_t memoryMain[OS_TASK_MEMORY(TEST_STACK)];

// a tick takes 10 ms here. These are the places which take nothing but a constant.
static const OsTick period = OS_MS(250);
static const OsTick table[] = { OS_MS(0), OS_MS(1), OS_MS(10), OS_MS(11) };
static uint8_t buffer[OS_MS(30)];

enum { TICKS = OS_MS(20) };

#ifdef TEST_MS
// the longest timeout there is, one millisecond more is one too many
static OsTick longest(void)
{
    return OS_MS(TEST_MS);
}
#endif

static void mainTask(void *param)
{
    (void)param;

    TEST_ASSERT(period == 25);
    TEST_ASSERT(table[0] == 0 && table[1] == 1 && table[2] == 1 && table[3] == 2);
    TEST_ASSERT(sizeof(buffer) == 3);
    TEST_ASSERT(TICKS == 2);

    switch(period) {
        case OS_MS(250):
            break;

        default:
            TEST_ASSERT(0);
    }

    // a number the compiler does not know is converted once it is known
    volatile uint16_t ms = 250;
    TEST_ASSERT(OS_MS(ms) == 25);

    ms = 251;
    TEST_ASSERT(OS_MS(ms) == 26);

    ms = 0;
    TEST_ASSERT(OS_MS(ms) == OS_NO_WAIT);

#if OS_CFG_TICK_32BIT
    // more than 32 bits on the way to a result which fits
    TEST_ASSERT(OS_MS(100000000) == 10000000);
#endif

#ifdef TEST_MS
    TEST_ASSERT(longest() == OS_WAIT_FOREVER - 1);
#endif

    // and it is the time a task sleeps for
    OsTick before = osTickCount();
    osDelay(OS_MS(30));
    TEST_ASSERT(osTickCount() - before == 3);

    testPass();
}

int main(void)
{
    osInit();

    osTaskCreate(mainTask, NULL, memoryMain, sizeof(memoryMain), 10);
    osRun();
}
