/*
 *  log.h
 *
 *  Copyright (C) 2019  Skip Hansen
 *
 *  This program is free software; you can redistribute it and/or modify it
 *  under the terms and conditions of the GNU General Public License,
 *  version 2, as published by the Free Software Foundation.
 *
 *  This program is distributed in the hope it will be useful, but WITHOUT
 *  ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 *  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 *  more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin St - Fifth Floor, Boston, MA 02110-1301 USA.
 * Copyright (C) 1987-2017 by Udo Munk
 *
 */
#ifndef _LOG_H_
#define _LOG_H_

// By default logging is sent to the screen only.  It can also be sent to the
// serial port by defining LOG_TO_BOTH or it can be sent
// to the serial port ONLY by defining LOG_TO_SERIAL

// By default only ALOG/ALOG_R (Always log) and ELOG/ELOG_R (Error log) are
// enabled.  These can be disabled by definining LOGGING_DISABLED.

// Debug logging can be enabled by defining DEBUG_LOGGING and
// verbose debug logging can be enabled by defining VERBOSE_DEBUG_LOGGING.

// use tiny printf replacment, not the standard one from the runtime library
#include "printf.h"

// Bit fields for gLogFlags
#define LOG_SERIAL            0x01
#define LOG_MONITOR           0x02

#define LOG_VERBOSE_SHIFT     2
#define LOG_SERIAL_VERBOSE    0x04
#define LOG_MONITOR_VERBOSE   0x08
#define LOG_BOTH_VERBOSE      (LOG_SERIAL_VERBOSE | LOG_MONITOR_VERBOSE)

#define LOG_CPM               0x10
#define LOG_DISABLED          0x20

#define LOG_IS_VERBOSE        0x40


#define LOG_BOTH              (LOG_SERIAL | LOG_MONITOR)
#define LOG_DEFAULT           (LOG_BOTH | LOG_SERIAL_VERBOSE | LOG_CPM)

extern int gLogFlags;

void LogPutc(char c,void * arg);
const char *Translate(const char *English);

// These are no longer implmented, implement again when needed
#define LOG_ENABLE()
#define LOG_DISABLE()
#define VLOG_DISABLE()
#define VLOG_ENABLE()


// These always log:
// ALOG - Normal messages 
#ifndef LOGGING_DISABLED
   void LogHex(int LogFlags,void *Data,int Len);
   #define _LOG(LogFlags,format, ...) \
      fctprintf(LogPutc,(void *)LogFlags,format,## __VA_ARGS__)

   #define _ALOG_FLAGS  ((gLogFlags & ~LOG_DISABLED) | LOG_BOTH)
   #define ALOG(format, ...) _LOG(_ALOG_FLAGS,"%s: " format,__FUNCTION__ ,## __VA_ARGS__)
   // (in the language that is set: see messages.c)
   #define ALOG_R(format, ...) _LOG(_ALOG_FLAGS,Translate(format),## __VA_ARGS__)
   // ELOG - error errors
   #define ELOG(format, ...) _LOG(LOG_BOTH,"%s: " format,__FUNCTION__ ,## __VA_ARGS__)
   #define ELOG_HEX(x,y) LogHex(_ALOG_FLAGS,x,y)
#else
   #define ALOG(format, ...)
   #define ALOG_R(format, ...)
   #define ELOG(format, ...)
   #define ELOG_HEX(x,y)
#endif


#ifdef DEBUG_LOGGING
   // These only log when debug is enabled
   #define _LOG_FLAGS  ((void *)(gLogFlags))

   // LOG - normal debug messages
   #define LOG(format, ...) _LOG(_LOG_FLAGS,"%s: " format,__FUNCTION__ ,## __VA_ARGS__)
   // LOG_R - raw debug messages (function name prefix not added) 
   #define LOG_R(format, ...) _LOG(_LOG_FLAGS,format,## __VA_ARGS__)

   #define LOG_HEX(x,y) LogHex(_LOG_FLAGS,x,y)
#else
   #define LOG_HEX(x,y)
   #define LOG(format, ...)
   #define LOG_R(format, ...)
#endif

#ifdef VERBOSE_DEBUG_LOGGING
   // VLOG - verbose debug messages enabled
   // LOG - normal debug messages
   #define _VLOG_FLAGS  ((void *)(gLogFlags))
//   #define VLOG(format, ...) if(!(gLogFlags & LOG_VERBOSE_DISABLED)) _LOG(_VLOG_FLAGS,"%s: " format,__FUNCTION__ ,## __VA_ARGS__)
   #define VLOG(format, ...) if(_LOG(gLogFlags | LOG_IS_VERBOSE,"%s: " format,__FUNCTION__ ,## __VA_ARGS__)
   // LOG_R - raw debug messages (function name prefix not added) 
   // #define VLOG_R(format, ...) if(!(gLogFlags & LOG_VERBOSE_DISABLED)) _LOG(_VLOG_FLAGS,format,## __VA_ARGS__)
   #define VLOG_R(format, ...) if(_LOG(gLogFlags | LOG_IS_VERBOSE,format,## __VA_ARGS__)
#else
   #define VLOG(format, ...)
   #define VLOG_R(format, ...)
#endif

#endif   // _LOG_H_

