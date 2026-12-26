#include <stdio.h>

#include "usb.h"
#include "cpm_io.h"

// a macro in some C libraries (picolibc)
#undef getchar

int getchar() {
  while(!usb_kbd_testc()) {
    IdlePoll();
  }
  return usb_kbd_getc();
}

