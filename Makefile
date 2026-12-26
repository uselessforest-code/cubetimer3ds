ifeq ($(strip $(DEVKITPRO)),)
$(error Install devkitPro 3ds-dev and set DEVKITPRO)
endif

CC    := $(DEVKITPRO)/devkitARM/bin/arm-none-eabi-gcc
TOOLS := $(DEVKITPRO)/tools/bin
CTRU  := $(DEVKITPRO)/libctru
ARCH  := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS := -std=gnu11 -O2 -Wall -mword-relocations -ffunction-sections -D__3DS__ $(ARCH) -I$(CTRU)/include
LIBS  := -L$(CTRU)/lib -lcitro2d -lcitro3d -lctru -lm
SRC   := source/main.c source/data.c source/scramble.c

all: cubetimer.3dsx

cubetimer.elf: $(SRC) source/data.h source/scramble.h
	$(CC) $(CFLAGS) -specs=3dsx.specs $(SRC) $(LIBS) -o $@

cubetimer.smdh: Makefile
	$(TOOLS)/smdhtool --create "Cube Timer" "Rubik's cube timer" "Rudi" $(CTRU)/default_icon.png $@

cubetimer.3dsx: cubetimer.elf cubetimer.smdh
	$(TOOLS)/3dsxtool cubetimer.elf $@ --smdh=cubetimer.smdh

clean:
	rm -f cubetimer.elf cubetimer.smdh cubetimer.3dsx
