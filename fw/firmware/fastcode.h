/*
 * FASTCODE: functions that run from the FPGA's internal RAM.
 *
 * The firmware normally executes from the serial flash, through a 4 KB cache.
 * The internal RAM is faster than a cache hit, never misses, and leaves the
 * cache to the rest of the code.  It is only 8 KB and also holds the stack, so
 * this is for the few loops that move disk data and text; the linker script
 * allows 2 KB and fails if there is more.
 *
 * start.s copies the code there.  It may call and be called by code in flash.
 */
#ifndef _FASTCODE_H_
#define _FASTCODE_H_

#define FASTCODE __attribute__((section(".fasttext"), noinline))

#endif
