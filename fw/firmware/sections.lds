/*
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or
distribute this software, either in source code form or as a compiled
binary, for any purpose, commercial or non-commercial, and by any
means.
*/

MEMORY
{
    FLASH (xr)  : ORIGIN = 0x0E000000, LENGTH = 0x20000
    RAM (xrw)   : ORIGIN = 0x0C000000, LENGTH = 0x1000000
    /* The start of the 8 KB internal RAM; the stack has the other 6 KB */
    FAST (xrw)  : ORIGIN = 0xFFFFE000, LENGTH = 0x800
}


SECTIONS {
    /* The program code and other data goes into FLASH */
    .text :
    {
        . = ALIGN(4);
        *(.text)           /* .text sections (code) */
        *(.text*)          /* .text* sections (code) */
        *(.rodata)         /* .rodata sections (constants, strings, etc.) */
        *(.rodata*)        /* .rodata* sections (constants, strings, etc.) */
        *(.srodata)        /* .rodata sections (constants, strings, etc.) */
        *(.srodata*)       /* .rodata* sections (constants, strings, etc.) */
        *(.eh_frame)

        . = ALIGN(4);
        _etext = .;        /* define a global symbol at end of code */
        _sidata = _etext;  /* This is used by the startup in order to initialize the .data secion */
    } >FLASH


    /* This is the initialized data section
    The program executes knowing that the data is in the RAM
    but the loader puts the initial values in the FLASH (inidata).
    It is one task of the startup to copy the initial values from FLASH to RAM. */
    .data : AT ( _sidata )
    {
        . = ALIGN(4);
        _sdata = .;        /* create a global symbol at data start; used by startup code in order to initialise the .data section in RAM */
        _ram_start = .;    /* create a global symbol at ram start for garbage collector */
        . = ALIGN(4);
        *(.data)           /* .data sections */
        *(.data*)          /* .data* sections */
        *(.sdata)           /* .sdata sections */
        *(.sdata*)          /* .sdata* sections */
        . = ALIGN(4);
        _edata = .;        /* define a global symbol at data end; used by startup code in order to initialise the .data section in RAM */
    } >RAM

    /* RAM-resident code (.ramtext).
       The SPI-flash erase/program routines must execute from RAM, never from
       flash, because the flash cannot serve instruction fetches while it is
       being erased or programmed.  Like .data, this is stored in FLASH and
       copied to RAM by the startup code before main() runs. */
    .ramtext : AT ( _sidata + SIZEOF(.data) )
    {
        . = ALIGN(4);
        _sramtext = .;
        *(.ramtext)
        *(.ramtext*)
        . = ALIGN(4);
        _eramtext = .;
    } >RAM
    _sramtext_load = LOADADDR(.ramtext);

    /* Code that runs from the internal RAM, see fastcode.h.  Also copied by
       the startup code. */
    .fasttext : AT ( _sidata + SIZEOF(.data) + SIZEOF(.ramtext) )
    {
        . = ALIGN(4);
        _sfasttext = .;
        *(.fasttext)
        . = ALIGN(4);
        _efasttext = .;
    } >FAST
    _sfasttext_load = LOADADDR(.fasttext);

    /* Uninitialized data section */
    .bss :
    {
        . = ALIGN(4);
        _sbss = .;         /* define a global symbol at bss start; used by startup code */
        *(.bss)
        *(.bss*)
        *(.sbss)
        *(.sbss*)
        *(COMMON)

        . = ALIGN(4);
        _ebss = .;         /* define a global symbol at bss end; used by startup code */
    } >RAM

    /* this is to define the start of the heap, and make sure we have a minimum size */
    .heap :
    {
        . = ALIGN(4);
        _heap_start = .;    /* define a global symbol at heap start */
    } >RAM
}
