# Operating system for Atmel AVR microcontrollers
#
#   make # builds main.c
#   make APP=examples/blink.c # builds another application
#   make APP="app/main.c app/uart.c" # an application made of several files, named after the first one
#   make MCU=atmega1284p F_CPU=20000000UL
#   make OPTIONS="-DOS_CFG_TICK_HZ=100 -DOS_CFG_AGING=0"
#   make OPTIMIZE="-Os -flto" # smaller and a bit faster
#   make flash PORT=COM3 # uploads it using the bootloader of Arduino Mega 2560
#   make flash PROGRAMMER=usbasp # uploads it using a programmer
#   make flash HEX=file.hex # uploads something else (tests built for the real thing)
#   make list # disassembly mixed with the source
#   make sizes # flash and memory taken by every file
#   make sim # runs it in simavr, the serial port is printed to the console
#   make test # runs the tests in simavr (python is needed)
#   make clean
#
# Works the same on Linux and Windows (cmd.exe included). What is needed: avr-gcc with
# avr-libc, make and avrdude for uploading.

MCU         ?= atmega2560
F_CPU       ?= 16000000UL
APP         ?= main.c
OPTIONS     ?=
OPTIMIZE    ?= -Os

# avrdude
PROGRAMMER  ?= wiring
BAUDRATE    ?= 115200

ifeq ($(OS),Windows_NT)
PORT        ?= COM3
PYTHON      ?= python
else
PORT        ?= /dev/ttyACM0
PYTHON      ?= python3
endif

BUILD       := build/$(MCU)
NAME        := $(basename $(notdir $(firstword $(APP))))
TARGET      := $(BUILD)/$(NAME)
HEX         ?= $(TARGET).hex

SOURCES     := $(APP) $(wildcard system/*.c)
OBJECTS     := $(addprefix $(BUILD)/,$(notdir $(SOURCES:.c=.o)))

VPATH       := $(sort $(dir $(SOURCES)))

# -mrelax: the linker turns call and jmp into rcall and rjmp wherever the target is
# close enough, which is nearly everywhere in the kernel. The linker is told how to
# optimize as well, that is where the code is generated with -flto.
CFLAGS      := -mmcu=$(MCU) -DF_CPU=$(F_CPU) $(OPTIONS) $(OPTIMIZE) -mrelax -std=gnu11 -g -Wall -Wextra \
               -ffunction-sections -fdata-sections -MMD -MP
LDFLAGS     := -mmcu=$(MCU) $(OPTIMIZE) -mrelax -Wl,--gc-sections -Wl,-Map=$(TARGET).map

# A bootloader is reached through a serial port and the flash is not ours to erase.
# A programmer finds its way on its own (add whatever it needs to AVRDUDE_FLAGS).
ifneq ($(filter $(PROGRAMMER),wiring arduino),)
AVRDUDE_FLAGS ?= -P $(PORT) -b $(BAUDRATE) -D
else
AVRDUDE_FLAGS ?=
endif

# make uses cmd.exe on Windows unless it finds sh, which speaks a different language
ifeq ($(OS),Windows_NT)
ifeq ($(shell echo $$0),$$0)
CMD         := 1
endif
endif

ifdef CMD
MKDIR        = if not exist "$(subst /,\,$1)" mkdir "$(subst /,\,$1)"
RMDIR        = if exist "$(subst /,\,$1)" rmdir /s /q "$(subst /,\,$1)"
else
MKDIR        = mkdir -p $1
RMDIR        = rm -rf $1
endif

.PHONY: all size sizes list flash sim test clean

all: $(TARGET).hex size

$(BUILD):
	$(call MKDIR,$(BUILD))

# Options the objects have been built with. Objects built for another clock or
# another configuration do not fit the new ones (the size of a task depends on
# it), so everything is built again once the options change.
ifneq ($(strip $(file <$(BUILD)/options)),$(strip $(CFLAGS)))
.PHONY: $(BUILD)/options
endif

$(BUILD)/options: | $(BUILD)
	$(file >$@,$(CFLAGS))

$(BUILD)/%.o: %.c $(BUILD)/options | $(BUILD)
	avr-gcc $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJECTS)
	avr-gcc $(LDFLAGS) $^ -o $@

$(TARGET).hex: $(TARGET).elf
	avr-objcopy -O ihex -R .eeprom $< $@

$(TARGET).lss: $(TARGET).elf
	avr-objdump -h -S $< > $@

size: $(TARGET).elf
	avr-size $<

sizes: $(OBJECTS)
	avr-size $^

list: $(TARGET).lss

flash: $(HEX)
	avrdude -p $(MCU) -c $(PROGRAMMER) $(AVRDUDE_FLAGS) -U flash:w:$(HEX):i

sim: $(TARGET).elf
	simavr -m $(MCU) -f $(F_CPU:UL=) $<

test:
	$(PYTHON) tests/run.py

clean:
	$(call RMDIR,build)

-include $(OBJECTS:.o=.d)
