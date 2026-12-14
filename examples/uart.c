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

// serial port driven by interrupts in both directions. Handlers deal with
// bytes, tasks deal with lines: waking a task up takes two context switches,
// which is too much to pay for every single byte (see "Interrupts" in the
// README). Nobody keeps the processor busy while a line is on its way out
// and a mutex keeps lines printed by different tasks in one piece.

#include <string.h>
#include "../system/system.h"

#define BAUD 57600
#include <util/setbaud.h>

// the longest line there is to receive, the zero which ends it included
#define LINE_SIZE 40

static uint8_t memoryEcho[OS_TASK_MEMORY(128)];
static uint8_t memoryClock[OS_TASK_MEMORY(128)];

// lines which have been received, up to four of them wait for the task
static OsQueue lines;
static uint8_t linesMemory[OS_QUEUE_MEMORY(LINE_SIZE, 4)];

// what is left of the line which is being sent, the semaphore is given
// once there is nothing left
static const char *volatile sending;
static OsSemaphore sent;

static OsMutex output;

// collects a line and passes it on once it is complete. Thanks to OS_ISR
// the task runs as soon as the handler returns, not a tick later.
OS_ISR(USART0_RX_vect)
{
    static char line[LINE_SIZE];
    static uint8_t length = 0;

    char byte = UDR0;

    if(byte != '\r' && byte != '\n') {
        // whatever does not fit is dropped
        if(length < LINE_SIZE - 1)
            line[length++] = byte;
    } else if(length) {
        // an empty line is skipped, which is what \n makes when it follows \r
        line[length] = 0;
        length = 0;

        // the line is lost if the queue is full, handlers never wait
        osQueueSendFromISR(&lines, line);
    }
}

// the transmitter is ready for the next byte
OS_ISR(USART0_UDRE_vect)
{
    char byte = *sending;

    if(byte) {
        UDR0 = byte;
        sending++;
    } else {
        // nothing left: the interrupt would come over and over again
        UCSR0B &= ~(1 << UDRIE0);
        osSemaphoreGiveFromISR(&sent);
    }
}

static void uartInit(void)
{
    UBRR0H = UBRRH_VALUE;
    UBRR0L = UBRRL_VALUE;

#if USE_2X
    UCSR0A |= (1 << U2X0);
#endif

    // 8 bits, no parity, 1 stop bit
    UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);
    UCSR0B = (1 << RXEN0) | (1 << TXEN0) | (1 << RXCIE0);
}

static void print(const char *text)
{
    // one line at a time
    osMutexLock(&output);

    // the handler takes it from here, we sleep until it is done
    sending = text;
    UCSR0B |= (1 << UDRIE0);
    osSemaphoreTake(&sent, OS_WAIT_FOREVER);

    osMutexUnlock(&output);
}

static void echo(void *parameters)
{
    (void)parameters;

    // lines are received right behind the prefix
    char text[6 + LINE_SIZE + 2] = "echo: ";

    while(1) {
        // sleeps until there is a whole line to deal with
        osQueueReceive(&lines, text + 6, OS_WAIT_FOREVER);

        strcat(text, "\r\n");
        print(text);
    }
}

static void clock(void *parameters)
{
    (void)parameters;

    OsTick wake = osTickCount();
    uint16_t seconds = 0;

    while(1) {
        osDelayUntil(&wake, OS_MS(1000));
        seconds++;

        char line[] = "uptime: 00000 s\r\n";
        uint16_t value = seconds;
        for(uint8_t i = 12; i >= 8; i--) {
            line[i] = '0' + value % 10;
            value /= 10;
        }

        print(line);
    }
}

int main(void)
{
    osInit();

    osQueueInit(&lines, linesMemory, LINE_SIZE, 4);
    osSemaphoreInit(&sent, 0, 1);

    uartInit();

    // whoever deals with the input is the more important one
    osTaskCreate(echo, NULL, memoryEcho, sizeof(memoryEcho), 2);
    osTaskCreate(clock, NULL, memoryClock, sizeof(memoryClock), 1);

    osRun();
}
