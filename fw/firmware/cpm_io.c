/*
 *  cpm_io.c
 *
 *  Copyright (C) 2019  Skip Hansen
 * 
 *  Code derived from Z80SIM
 *  Copyright (C) 1987-2017 by Udo Munk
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

/*
 * This module contains the I/O handlers for hardware required for
 * a CP/M / MP/M system.
 * 
 * The I/O ports are compatiable with the cpmsim from the z80pack project by
 * Udo Munk (* https://github.com/udo-munk/z80pack.git)
 *
 */

#include <stdint.h>
#include <stdbool.h>
#include "string.h"

#include "ff.h"
#include "cpm_io.h"
#include "usb.h"
#include "vt100.h"
#include "misc.h"
#include "rtc.h"
#include "messages.h"
#include "fastcode.h"
#include "fwinfo.h"

// #define DEBUG_LOGGING
// #define VERBOSE_DEBUG_LOGGING
#include "log.h"

#define CPM_SECTOR_SIZE       128
#define WRITE_FLUSH_TO        500      // .5 seconds
#define MULTICOMP_DRIVE_SIZE  (1024*1024*8)  // 8mb

const struct {
   const char *Desc;
   uint32_t FileSize;
   uint16_t Tracks;
   uint16_t Sectors;
} FormatLookup[] = {
   { "8 inch SSSD floppy", 256256, 77, 26 },
   { "4 MB z80pack hard disk", 4177920, 255, 128 },
   { "8 MB Multicomp hard disk", 8388608, 256, 128 },
   { "512 MB hard disk", 536870912, 256, 16384 },
   {NULL}   // end of table
};

typedef enum {
   DSK_FLOPPY_SSSD,
   DSK_Z80PACK_4MB,
   DSK_MULTICOMP_8MB,
   DSK_Z80PACK_512MB,
   NUM_DSK_TYPES
} DiskType;

const char *DiskTypeDesc[] = {
   "241K Floppy disk",
   "  4MB Z80Pack HD",
   "8MB Multicomp HD",
   "512MB Z80Pack HD",
   NULL
};


/*
 * Structure for the disk images
 */
struct dskdef {
   unsigned int tracks;
   unsigned int sectors;
   bool bFlushWriteCache;
   bool bMultiCompDrive;
   bool bNeedRelogin;        // set after a runtime swap: writes refused until re-login
   FIL *fp;           // file object strcture
   DiskType Type;
   char ImageName[13];       // source 8.3 filename, for the swap menu
};

FIL FpArray[MAX_MOUNTED_DRIVES+1];
#define BOOT_FILE_INDEX       MAX_MOUNTED_DRIVES

// Cluster maps of the disk images, for FatFs' fast seek.  Without one, each
// seek backwards follows the cluster chain in the FAT from the start of the
// image.  A map takes 2 words per fragment of the file, plus 2.
#define CLUSTER_MAP_WORDS     1024     // up to 511 fragments
static DWORD gClusterMap[MAX_MOUNTED_DRIVES+1][CLUSTER_MAP_WORDS];
static bool gClusterMapTried[MAX_MOUNTED_DRIVES+1];

int gMountedDrives;
uint32_t gWriteFlushTimeout;
FIL *gSystemFp;
MapMode gMountMode;
unsigned char gZ80_ResetRequest;

// possible drives A: -> P:/
struct dskdef gDisks[MAX_LOGICAL_DRIVES];

uint8_t gDiskStatus;

static BYTE clkcmd;		/* clock command */
static BYTE clkfmt = 0;		/* clock format, 0 = BCD, 1 = decimal */

static void fdco_out(uint8_t Data);
void CopyToZ80(uint8_t *pTo,uint8_t *pFrom,int Len);
void CopyFromZ80(uint8_t *pTo,uint8_t *pFrom,int Len);
MapMode MountBootDrive(void);
void ListMountedDrives(DiskType Type);

FASTCODE void CopyToZ80(uint8_t *pTo,uint8_t *pFrom,int Len)
{
   VLOG("Copying %d bytes from 0x%x to 0x%x\n",Len,(unsigned int) pFrom,
       (unsigned int) pTo);

   while(Len -- > 0) {
      *pTo = *pFrom++;
      pTo += 4;
   }
}

FASTCODE void CopyFromZ80(uint8_t *pTo,uint8_t *pFrom,int Len)
{
   VLOG("Copying %d bytes from 0x%x to 0x%x\n",Len,(unsigned int) pFrom,
       (unsigned int) pTo);

   while(Len -- > 0) {
      *pTo++ = *pFrom;
      pFrom += 4;
   }
}

/*
 *	Convert an integer to BCD
 */
static int to_bcd(int val)
{
   register int i = 0;

   while (val >= 10) {
      i += val / 10;
      i <<= 4;
      val %= 10;
   }
   i += val;
   return (i);
}

/*
 *	Calculate number of days since 1.1.1978
 *	CP/M 3 and MP/M 2 are Y2K bug fixed and can handle the date,
 *	so the Y2K bug here is intentional.
 */
static int get_date(struct tm *t)
{
   register int i;
   register int val = 0;
   
   for (i = 1978; i < 1900 + t->tm_year; i++) {
      val += 365;
      if (i % 4 == 0)
         val++;
   }
   val += t->tm_yday + 1;
   return(val);
}

/*
 *	I/O handler for write clock command:
 *	set the wanted clock command
 *	toggle BCD/decimal format if toggle command (255)
 */
static void clkc_out(BYTE data)
{
   clkcmd = data;
   if (data == 255)
      clkfmt = clkfmt ^ 1;
}

/*
 *	I/O handler for read clock data:
 *	dependent on the last clock command the following
 *	informations are returned from the system clock:
 *		0 - seconds in BCD or decimal
 *		1 - minutes in BCD or decimal
 *		2 - hours in BCD or decimal
 *		3 - low byte number of days since 1.1.1978
 *		4 - high byte number of days since 1.1.1978
 *		5 - day of month in BCD or decimal
 *		6 - month in BCD or decimal
 *		7 - year in BCD or decimal
 *	for every other clock command a 0 is returned
 */
static BYTE clkd_in(void)
{
   struct tm *t;
   register int val;

   t = rtc_read();
   
   switch(clkcmd) {
   case 0:			/* seconds */
      if (clkfmt)
         val = t->tm_sec;
      else
         val = to_bcd(t->tm_sec);
      break;
   case 1:			/* minutes */
      if (clkfmt)
         val = t->tm_min;
      else
         val = to_bcd(t->tm_min);
      break;
   case 2:			/* hours */
      if (clkfmt)
         val = t->tm_hour;
      else
         val = to_bcd(t->tm_hour);
      break;
   case 3:			/* low byte days */
      val = get_date(t) & 255;
      break;
   case 4:			/* high byte days */
      val = get_date(t) >> 8;
      break;
   case 5:			/* day of month */
      if (clkfmt)
         val = t->tm_mday;
      else
         val = to_bcd(t->tm_mday);
      break;
   case 6:			/* month */
      if (clkfmt)
         val = t->tm_mon;
      else
         val = to_bcd(t->tm_mon);
      break;
   case 7:			/* year */
      if (clkfmt)
         val = t->tm_year;
      else
         val = to_bcd(t->tm_year);
      break;
   default:
      val = 0;
      break;
   }
   return((BYTE) val);
}

/*
 *	I/O handler for write clock data:
 *	under UNIX the system clock only can be set by the
 *	super user, so we do nothing here
 */
static void clkd_out(BYTE data)
{
   data = data; /* to avoid compiler warning */
}

// This routine is called when the Z80 performs an IO read operation
void HandleIoIn(uint8_t IoPort)
{
   uint8_t Ret;
   int Data = -1;

   switch(IoPort) {
      case 1:  // console data
         if(!usb_kbd_testc()) {
            VLOG("Waiting for console input, z80_con_status: 0x%x\n",
                z80_con_status);
            while(!usb_kbd_testc() && !gZ80_ResetRequest) {
               IdlePoll();
            }
            VLOG("Continuing\n");
         }
         if(!gZ80_ResetRequest) {
            Data = (uint8_t) (usb_kbd_getc() & 0x7f);
            if(!usb_kbd_testc()) {
               z80_con_status = 0;
               VLOG("No more data available, z80_con_status: 0x%x\n",
                    z80_con_status);
            }
         }
         break;

      case 14: // FDC status
         Data = gDiskStatus;
         break;
         
      case 25: // clock command
         if (have_rtc) {
            Data = clkcmd;
         }
         else {
            ELOG("Unexpected input from port 0x%x\n",IoPort);
         }
         break;
         
      case 26: // clock data
         if (have_rtc) {
            rtc_poll();
            Data = clkd_in();
         }
         else {
            ELOG("Unexpected input from port 0x%x\n",IoPort);
         }
         break;
         
// The following are implemented in hardware so we should never see them here
      case 0:  // console status
      case 10: // FDC drive
      case 11: // FDC track
      case 12: // FDC sector (low)
      case 15: // DMA destination address low
      case 16: // DMA destination address high
      case 17: // FDC sector high

// We don't expect these ports to be read
      case 13: // FDC command
         ELOG("Unexpected input from port 0x%x\n",IoPort);
         break;

      case 30: // CPU speed low
         Data = 25;
         break;

      case 31: // CPU speed high
         Data = 0;
         break;

   // The following are not used implemented
      case 2:  // printer status
      case 3:  // printer data
      case 4:  // auxiliary status
      case 5:  // auxiliary data
   // The following are not used or needed for cp/m 2
      case 20: // MMU initialisation
      case 21: // MMU bank select
      case 22: // MMU select segment size (in pages a 256 bytes)
      case 23: // MMU write protect/unprotect common memory segment

      case 27: // 10ms timer causing maskable interrupt
      case 28: // x * 10ms delay circuit for busy waiting loops
      case 29: // hardware control
      case 40: // passive socket #1 status
      case 41: // passive socket #1 data
      case 42: // passive socket #2 status
      case 43: // passive socket #2 data
      case 44: // passive socket #3 status
      case 45: // passive socket #3 data
      case 46: // passive socket #4 status
      case 47: // passive socket #4 data
      case 50: // client socket #1 status
      case 51: // client socket #1 data
      default:
         Data = 0;
         ELOG("Input from port 0x%x ignored\n",IoPort);
         break;
   }

   if(Data != -1) {
      z80_in_data = (uint8_t) Data;
      VLOG("%d <- 0x%x\n",IoPort,Data);
   }
}

// This routine is called when the Z80 performs an IO write operation
void HandleIoOut(uint8_t IoPort,uint8_t Data)
{
   switch(IoPort) {
      case 1:  // console data
         vt100_putc(Data);
         if(gLogFlags & LOG_CPM) {
            UartPutc(Data);
         }
         break;

      case 13: // FDC command
         VLOG("0x%x -> %d\n",Data,IoPort);
         fdco_out(Data);
         break;

// The following are implemented in hardware so we should never see them here
      case 10: // FDC drive
      case 11: // FDC track
      case 12: // FDC sector (low)
      case 14: // FDC status
      case 15: // DMA destination address low
      case 16: // DMA destination address high
      case 17: // FDC sector high
         ELOG("Unexpected output of 0x%x to port 0x%x\n",Data,IoPort);
         break;

      case 25: // clock command
         if (have_rtc) {
            clkc_out(Data);
         }
         else {
            ELOG("Unexpected output of 0x%x to port 0x%x\n",Data,IoPort);
         }
         break;
         
      case 26: // clock data
         if (have_rtc) {
            clkd_out(Data);
         }
         else {
            ELOG("Unexpected output of 0x%x to port 0x%x\n",Data,IoPort);
         }
         break;
         
   // The following are not used implemented
      case 2:  // printer status
      case 3:  // printer data
      case 4:  // auxiliary status
      case 5:  // auxiliary data
   // The following are not used or needed for cp/m 2
      case 20: // MMU initialisation
      case 21: // MMU bank select
      case 22: // MMU select segment size (in pages a 256 bytes)
      case 23: // MMU write protect/unprotect common memory segment

      case 27: // 10ms timer causing maskable interrupt
      case 28: // x * 10ms delay circuit for busy waiting loops
      case 29: // hardware control
      case 30: // CPU speed low
      case 31: // CPU speed high
      case 40: // passive socket #1 status
      case 41: // passive socket #1 data
      case 42: // passive socket #2 status
      case 43: // passive socket #2 data
      case 44: // passive socket #3 status
      case 45: // passive socket #3 data
      case 46: // passive socket #4 status
      case 47: // passive socket #4 data
      case 50: // client socket #1 status
      case 51: // client socket #1 data
      default:
         if(IoPort == 0x32 && vt100_get_terminal() == TERM_ITT3030) {
         // On the ITT 3030 this port is the beeper, and programs make
         // sound by switching it on and off themselves, thousands of
         // times.  There is no sound here; a message for each of those
         // would bury the screen and bring the program to a crawl.
            break;
         }
         ELOG("Output of 0x%x to port 0x%x ignored\n",Data,IoPort);
         break;
   }
}

// Make the cluster map of an image.  This is done when the image is first
// used, not when it is mounted: it reads the whole cluster chain, which takes
// a while for a 512 MB image.  If it can't be done the image still works, with
// normal seeks.
static void MakeClusterMap(FIL *fp)
{
   int i = fp - FpArray;
   FRESULT Err;

   gClusterMapTried[i] = true;
   gClusterMap[i][0] = CLUSTER_MAP_WORDS;
   fp->cltbl = gClusterMap[i];
   if((Err = f_lseek(fp,CREATE_LINKMAP)) != FR_OK) {
      LOG("No cluster map for image %d: %d\n",i,Err);
      fp->cltbl = NULL;
      fp->err = 0;   // a failure here must not make the file unusable
   }
}

/*
 * I/O handler for write FDC command:
 * transfer one sector in the wanted direction,
 * 0 = read, 1 = write
 *
 * The status byte of the FDC is set as follows:
 *   0 - ok
 *   1 - illegal drive
 *   2 - illegal track
 *   3 - illegal sector
 *   4 - seek error
 *   5 - read error
 *   6 - write error
 *   7 - illegal command to FDC
 */
static void fdco_out(uint8_t Data)
{
   register int i;
   unsigned long pos;
   uint8_t status = 0;  // Assume the best
   FIL *fp = NULL;
   FRESULT Err;
   UINT Wrote;
   UINT Read;
   uint8_t Buf[CPM_SECTOR_SIZE];
   uint8_t Drive = z80_drive;
   uint8_t Track = z80_track;
   uint16_t Sector = (z80_sector_msb << 8) + z80_sector_lsb;
   uint16_t DmaAdr = (z80_dma_msb << 8) + z80_dma_lsb;
   void *pBuf = (void *) ((DmaAdr << 2) + Z80_MEMORY_ADR);
   struct dskdef *pDisk = &gDisks[Drive];

   do {
      if(Data > 1) {
         ELOG("Invalid command %d\n",Data);
         status = 7;
         break;
      }
      VLOG("Disk %s %d:%d:%d @ 0x%x\n",Data == 0 ? "read" : "write",
           Drive,Track,Sector,DmaAdr);
      if(Drive >= MAX_LOGICAL_DRIVES || (fp = pDisk->fp) == NULL) {
         ELOG("Invalid drive %d\n",Drive);
         status = 1;
         break;
      }
      if(Track > pDisk->tracks) {
         ELOG("Invalid track %d\n",Track);
         status = 2;
         break;
      }
      if(Sector > pDisk->sectors) {
         ELOG("Invalid sector %d\n",Sector);
         status = 3;
         break;
      }

      // Runtime disk-swap support.  A read of A: track 0 means CP/M is
      // (warm) booting, which re-logs every drive, so clear the swap guard.
      if(Data == 0 && Drive == 0 && Track == 0) {
         for(i = 0; i < MAX_LOGICAL_DRIVES; i++) {
            gDisks[i].bNeedRelogin = false;
         }
      }
      // Refuse writes to a just-swapped drive until CP/M re-logs it, so the
      // old disk's cached allocation data cannot corrupt the new image.
      if(Data == 1 && pDisk->bNeedRelogin) {
         ELOG("Write to %c: refused, disk swapped: warm-boot (^C) to re-log\n",
              'A' + Drive);
         status = 6;
         break;
      }

      pos = (((long)Track) * ((long)pDisk->sectors) + Sector - 1) << 7;

      if(pDisk->bMultiCompDrive) {
         if(Drive == 0 && Track == 0) {
         // special case for system track
            fp = &FpArray[BOOT_FILE_INDEX];
         }
         else if(Drive > 0) {
         // Add offset in SD card image for this drive
            pos += MULTICOMP_DRIVE_SIZE * Drive;
         }
         Drive = 0;
         pDisk = gDisks;
      }
      // With a cluster map a seek stops at the end of the file, and what is
      // written then would end up in the wrong place.  (Without one the image
      // would grow, and no longer be recognized by its size.)
      if(pos >= f_size(fp)) {
         ELOG("Sector is beyond the end of the image\n");
         status = 3;
         break;
      }
      if(!gClusterMapTried[fp - FpArray]) {
         MakeClusterMap(fp);
      }
      if((Err = f_lseek(fp,pos)) != FR_OK) {
         ELOG("f_lseek failed: %d\n",Err);
         status = 4;
         break;
      }

      switch(Data) {
         case 0:  /* read */
            leds = LED_GREEN;
            if((Err = f_read(fp,&Buf,CPM_SECTOR_SIZE,&Read)) != FR_OK) {
               ELOG("f_read failed: %d\n",Err);
               status = 5;
            }
            else if(Read != CPM_SECTOR_SIZE) {
               ELOG("Short read failure, read %d, requested %d\n",Read,
                    CPM_SECTOR_SIZE);
               status = 5;
            }
            else {
               CopyToZ80(pBuf,Buf,CPM_SECTOR_SIZE);
            }
            leds = 0;
            break;

         case 1:  /* write */
            leds = LED_GREEN;
            CopyFromZ80(Buf,pBuf,CPM_SECTOR_SIZE);
            if((Err = f_write(fp,Buf,CPM_SECTOR_SIZE,&Wrote)) != FR_OK) {
               ELOG("f_write failed: %d\n",Err);
               status = 6;
            }
            else if(Wrote != CPM_SECTOR_SIZE) {
               ELOG("Short write failure, wrote %d, requested %d\n",Wrote,
                    CPM_SECTOR_SIZE);
               status = 6;
            }
            else {
               gWriteFlushTimeout = ticks_ms() + WRITE_FLUSH_TO;
               pDisk->bFlushWriteCache = true;
            }
            leds = 0;
            break;

         default:    /* illegal command */
            ELOG("Invalid command 0x%x\n",Data);
            status = 7;
            break;
      }
   } while(false);

   gDiskStatus = status;
   if(status != 0) {
      ELOG("%s command failed, Disk %c T:%d, S:%d, status: %d\n",
           Data == 0 ? "Read" : "Write",'A' + Drive,Track,Sector,status);
   }
}

// The disk geometry is not stored on the media, it is compiled into the CBIOS
// per drive letter.  The stock z80pack CP/M 2.2 CBIOS has 8" floppies on
// A: .. D:, 4 MB hard disks on I: and J:, and (newer versions) a 512 MB hard
// disk on P:.  An image of the wrong type on a drive reads as garbage -
// typically an empty directory - and a drive letter the CBIOS does not know
// gives "Bdos Err On x: Select".  Catch both here instead.
static bool Z80packDriveOk(int Drive,int Type)
{
   switch(Type) {
      case DSK_FLOPPY_SSSD:
         return Drive >= 0 && Drive <= 3;
      case DSK_Z80PACK_4MB:
         return Drive == 8 || Drive == 9;
      case DSK_Z80PACK_512MB:
         return Drive == 15;
   }
   return false;
}

static const char *Z80packDrivesFor(int Type)
{
   switch(Type) {
      case DSK_FLOPPY_SSSD:
         return "A: - D:";
      case DSK_Z80PACK_4MB:
         return "I: or J:";
      case DSK_Z80PACK_512MB:
         return "P:";
   }
   return "no z80pack drive";
}

// Filename "driveX.dsk" where x= 'a' -> 'p'
int MountCpmDrive(char *Filename,FSIZE_t ImageSize)
{
   int Drive = Filename[5] - 'A';
   int Ret = 1;
   int i;
   FRESULT Err;
   FIL *Fp = &FpArray[gMountedDrives];

   do {
      LOG("mounting %s\n",Filename);
      if(gMountedDrives >= MAX_MOUNTED_DRIVES) {
         ELOG("Can't mount '%s', %d drives are already mounted\n",Filename,
              gMountedDrives);
         break;
      }

      if(Drive < 0 || Drive >= MAX_LOGICAL_DRIVES) {
         ELOG("Can't mount '%s', invalid drive\n",Filename);
         break;
      }

      for(i = 0; FormatLookup[i].Desc != NULL; i++) {
         if(ImageSize == FormatLookup[i].FileSize) {
            gDisks[Drive].sectors = FormatLookup[i].Sectors;
            gDisks[Drive].tracks = FormatLookup[i].Tracks;
            gDisks[Drive].Type = i;
            break;
         }
      }

      if(FormatLookup[i].Desc == NULL) {
         LOG("Couldn't mount '%s', disk format not supported\n",Filename);
         break;
      }

      if(gMountMode == MAP_Z80PACK && !Z80packDriveOk(Drive,i)) {
         ALOG_R("Not mounting %s: a %s image can only be %s\n",
                Filename,FormatLookup[i].Desc,Z80packDrivesFor(i));
         break;
      }

      if((Err = f_open(Fp,Filename,FA_READ | FA_WRITE)) != FR_OK) {
         ELOG("Couldn't open %s, %d\n",Filename,Err);
         break;
      }
      gMountedDrives++;
      gDisks[Drive].fp = Fp;
      gDisks[Drive].bNeedRelogin = false;
      strcpy(gDisks[Drive].ImageName,Filename);
      LOG("Mounted %s image on %c:\n",FormatLookup[gDisks[Drive].Type].Desc,
          'A' + Drive);
      Ret = 0;
   } while(false);

   return Ret;
}

int LoadImage(const char *Filename,FSIZE_t Len)
{
   FIL File;
   FIL *Fp = &File;
   FRESULT Err;
   uint8_t Buf[CPM_SECTOR_SIZE];
   int Bytes2Read;
   int BytesRead = 0;
   UINT Read;
   uint8_t *pBuf = (uint8_t *) Z80_MEMORY_ADR;
   bool bFileOpen = false;

   do {
      if((Err = f_open(Fp,Filename,FA_READ)) != FR_OK) {
         ELOG("Couldn't open %s, %d\n",Filename,Err);
         break;
      }
      bFileOpen = true;
      while(BytesRead < Len) {
         Bytes2Read = Len - BytesRead;
         if(Bytes2Read > sizeof(Buf)) {
            Bytes2Read = sizeof(Buf);
         }
         if((Err = f_read(Fp,&Buf,Bytes2Read,&Read)) != FR_OK) {
            ELOG("f_read failed: %d\n",Err);
            break;
         }
         else if(Read != Bytes2Read) {
            ELOG("Short read failure, read %d, requested %d\n",Read,
                 Bytes2Read);
            Err = -1;
            break;
         }
         CopyToZ80(pBuf,Buf,Read);
         BytesRead += Bytes2Read;
         pBuf += Bytes2Read << 2;
      }
   } while(false);

   if(bFileOpen) {
      if((Err = f_close(Fp)) != FR_OK) {
         ELOG("f_close failed: %d\n",Err);
      }
   }

   return Err;
}


// Load track 0, sector 1 from the A: drive into memory
void LoadDefaultBoot()
{
   FIL *fp = gMountMode == MAP_Z80PACK ? gDisks[0].fp : gSystemFp;
   uint8_t Buf[CPM_SECTOR_SIZE];
   UINT Read;
   void *pBuf = (void *) Z80_MEMORY_ADR;
   FRESULT Err;

   do {
      if(fp == NULL) {
         ELOG("Couldn't read boot sector, system drive not mounted\n");
         break;
      }
      if((Err = f_lseek(fp,0)) != FR_OK) {
         ELOG("f_lseek failed: %d\n",Err);
         break;
      }

      if((Err = f_read(fp,&Buf,CPM_SECTOR_SIZE,&Read)) != FR_OK) {
         ELOG("f_read failed: %d\n",Err);
         break;
      }
#ifdef VERBOSE_DEBUG_LOGGING
      LOG("Boot sector:\n");
      LOG_HEX(Buf,CPM_SECTOR_SIZE);
#endif
      CopyToZ80(pBuf,Buf,CPM_SECTOR_SIZE);
   } while(false);
}

void UartPutc(char c)
{
   uart = (uint32_t) c;
}

// Characters received by the UART are console input, the same as those typed on
// the USB keyboard.  What does not fit in the keyboard queue stays in the
// UART's FIFO (16 characters) until there is room.
void SerialPoll()
{
   static int HaveRx = -1;
   uint32_t Data;

   if(HaveRx < 0) {
      HaveRx = (FpgaFeatures() & FPGA_FEATURE_UART_RX) != 0;
   }
   while(HaveRx && !usb_kbd_full()) {
      Data = uart;
      if(!(Data & UART_RX_VALID)) {
         break;
      }
      if(((char) Data) == 0x1c) {
      // Use control '\' for F12 for now
         gFunctionRequest = 12;
      }
      else {
         usb_kbd_inject((char) Data);
      }
   }
}

void LogPutc(char c,void *arg)
{
   int LogFlags = (int) arg;

   if(!(LogFlags & LOG_DISABLED)) {
      if(LogFlags & LOG_IS_VERBOSE) {
      // Shift LOG_SERIAL_VERBOSE & LOG_MONITOR_VERBOSE into position
         LogFlags >>= LOG_VERBOSE_SHIFT;
      }
      if(LogFlags & LOG_SERIAL) {
         UartPutc(c);
      }

      if(LogFlags & LOG_MONITOR) {
         PrintfPutc(c);
      }
   }
}

void PrintfPutc(char c)
{
   // the firmware's messages are UTF-8, see messages.c
   if(c == '\n') {
      vt100_put_utf8((uint8_t) '\r');
      vt100_put_utf8((uint8_t) c);
   }
   else {
      vt100_put_utf8((uint8_t) c);
   }
}

#ifndef LOGGING_DISABLED
void LogHex(int LogFlags,void *Data,int Len)
{
   int i;
   uint8_t *cp = (uint8_t *) Data;

   for(i = 0; i < Len; i++) {
      if(i != 0 && (i & 0xf) == 0) {
         _LOG(LogFlags,"\n");
      }
      else if(i != 0) {
         _LOG(LogFlags," ");
      }
      _LOG(LogFlags,"%02x",cp[i]);
   }
   if(((i - 1) & 0xf) != 0) {
      _LOG(LogFlags,"\n");
   }
}
#endif

// Runtime disk swap: the dialog behind F10 and the setup menu (see
// SwapDiskMenu in setup.c, which gives it a screen of its own).  Replaces the
// image backing a mounted drive without a power cycle.  Data drives (B: .. P:)
// are made read-only until CP/M re-logs the new disk (see fdco_out); the
// caller gets that going with a Ctrl-C once the screen is back.  The system
// drive A: is swapped by rebooting onto the new disk.
//
// Any *.DSK file on the USB drive that is not currently mounted and is the
// same type as the drive being replaced can be swapped in.  Only files named
// DRIVEx.DSK are mounted automatically at power-on, so images meant purely for
// swapping should be given other names (GAMES.DSK, ITT03.DSK, ...).
#define SWAP_MAX_IMAGES    24

static char SwapGetKey(void)
{
   while(!usb_kbd_testc()) {
      IdlePoll();
   }
   return usb_kbd_getc();
}

int SwapDisk(void)
{
   DIR Dir;
   FILINFO Info;
   FRESULT Err;
   char Avail[SWAP_MAX_IMAGES][13];
   char OldName[13];
   int NumAvail = 0;
   bool bMore = false;
   int i;
   int Slot;
   int Type;
   int Choice;
   int Digits;
   char c;
   char *cp;
   struct dskdef *pDisk;

   if(gMountMode != MAP_Z80PACK) {
      ALOG_R("\nDisk swap is only supported in z80pack mode.\n");
      return SWAP_NONE;
   }

   ALOG_R("\n--- Swap disk (F10) ---\nMounted drives:\n");
   for(i = 0; i < MAX_LOGICAL_DRIVES; i++) {
      if(gDisks[i].fp != NULL && !gDisks[i].bMultiCompDrive) {
         ALOG_R("  %c: %-12s %s\n",'A' + i,gDisks[i].ImageName,
                FormatLookup[gDisks[i].Type].Desc);
      }
   }

   // Which drive to replace
   ALOG_R("\nDrive to replace (ESC cancels): ");
   c = SwapGetKey();
   if(c == 0x1b) {
      ALOG_R("cancelled\n");
      return SWAP_NONE;
   }
   if(c >= 'a' && c <= 'z') {
      c -= 0x20;
   }
   ALOG_R("%c\n",c);
   Slot = c - 'A';
   if(Slot < 0 || Slot >= MAX_LOGICAL_DRIVES || gDisks[Slot].fp == NULL ||
      gDisks[Slot].bMultiCompDrive) {
      ALOG_R("%c: is not a mounted drive\n",c);
      return SWAP_NONE;
   }
   pDisk = &gDisks[Slot];
   Type = pDisk->Type;

   // Collect the *.DSK images of the same type that are not already mounted.
   // (A different type cannot work: the geometry of each drive is fixed in
   // the CBIOS.)
   if((Err = f_opendir(&Dir,"")) != FR_OK) {
      ELOG("f_opendir failed: %d\n",Err);
      return SWAP_NONE;
   }
   for( ; ; ) {
      Err = f_readdir(&Dir,&Info);
      if(Err != FR_OK || Info.fname[0] == 0) {
         break;
      }
      if((Info.fattrib & AM_DIR) || Info.fname[0] == '.' || Info.fname[0] == '_') {
         continue;
      }
      cp = strstr(Info.fname,".DSK");
      if(cp == NULL || cp[4] != 0) {
         continue;
      }
      if(Info.fsize != FormatLookup[Type].FileSize) {
         continue;
      }
      for(i = 0; i < MAX_LOGICAL_DRIVES; i++) {
         if(gDisks[i].fp != NULL &&
            strcmp(gDisks[i].ImageName,Info.fname) == 0) {
            break;
         }
      }
      if(i < MAX_LOGICAL_DRIVES) {
         continue;   // already mounted
      }
      if(NumAvail < SWAP_MAX_IMAGES) {
         strcpy(Avail[NumAvail],Info.fname);
         NumAvail++;
      }
      else {
         bMore = true;
      }
   }
   f_closedir(&Dir);

   if(NumAvail == 0) {
      ALOG_R("No other %s images (*.DSK, %lu bytes) on the USB drive.\n",
             FormatLookup[Type].Desc,(unsigned long)FormatLookup[Type].FileSize);
      return SWAP_NONE;
   }
   ALOG_R("\n%s images available for %c:\n",FormatLookup[Type].Desc,'A' + Slot);
   for(i = 0; i < NumAvail; i++) {
      ALOG_R("  %2d: %s\n",i + 1,Avail[i]);
   }
   if(bMore) {
      ALOG_R("  (more images exist than can be listed)\n");
   }

   // Which image to put there (multi-digit, Enter confirms)
   ALOG_R("Image number (1-%d, Enter confirms, ESC cancels): ",NumAvail);
   Choice = 0;
   Digits = 0;
   for( ; ; ) {
      c = SwapGetKey();
      if(c == 0x1b) {
         ALOG_R("cancelled\n");
         return SWAP_NONE;
      }
      if(c == '\r' || c == '\n') {
         break;
      }
      if(c >= '0' && c <= '9' && Digits < 3) {
         Choice = Choice * 10 + (c - '0');
         Digits++;
         ALOG_R("%c",c);
      }
   }
   ALOG_R("\n");
   if(Digits == 0) {
      ALOG_R("cancelled\n");
      return SWAP_NONE;
   }
   Choice -= 1;
   if(Choice < 0 || Choice >= NumAvail) {
      ALOG_R("invalid choice\n");
      return SWAP_NONE;
   }

   if(Slot == 0) {
      ALOG_R("Swapping A: reboots CP/M and loses any running program.\n");
      ALOG_R("Continue? (y/N): ");
      c = SwapGetKey();
      ALOG_R("%c\n",c);
      if(!IsYes(c)) {
         ALOG_R("cancelled\n");
         return SWAP_NONE;
      }
   }

   // Perform the swap: flush and close the old image, open the new one.
   // Geometry is unchanged because the new image is the same type.
   strcpy(OldName,pDisk->ImageName);
   FlushWriteCache();
   f_sync(pDisk->fp);
   f_close(pDisk->fp);
   gClusterMapTried[pDisk->fp - FpArray] = false;  // f_open drops the old map
   if((Err = f_open(pDisk->fp,Avail[Choice],FA_READ | FA_WRITE)) != FR_OK) {
      ELOG("Couldn't open %s: %d\n",Avail[Choice],Err);
      // Put the previous image back so the drive stays usable
      if((Err = f_open(pDisk->fp,OldName,FA_READ | FA_WRITE)) != FR_OK) {
         ELOG("Couldn't re-open %s: %d - drive %c: is now unusable, please reboot\n",
              OldName,Err,'A' + Slot);
         pDisk->fp = NULL;
      }
      else {
         ALOG_R("%c: left unchanged (%s)\n",'A' + Slot,OldName);
      }
      return SWAP_NONE;
   }
   strcpy(pDisk->ImageName,Avail[Choice]);

   if(Slot == 0) {
      ALOG_R("A: swapped to %s - rebooting\n",Avail[Choice]);
      gZ80_ResetRequest = 1;
      return SWAP_REBOOT;
   }

   pDisk->bNeedRelogin = true;
   ALOG_R("%c: swapped to %s (warm-booting to re-log; press ^C if a program is running)\n",
          'A' + Slot,Avail[Choice]);
   return SWAP_RELOGIN;
}

void FlushWriteCache()
{
   int i;
   FRESULT Err;

   for(i = 0; i < MAX_LOGICAL_DRIVES; i++) {
      if(gDisks[i].bFlushWriteCache) {
         gDisks[i].bFlushWriteCache = false;
         if(gDisks[i].bMultiCompDrive) {
            LOG("Flushing Multicomp write cache\n");
         }
         else {
            LOG("Flushing write cache drive %c\n",'A' + i);
         }
         if((Err = f_sync(gDisks[i].fp)) != FR_OK) {
            ELOG("f_sync failed: %d\n",Err);
         }
      }
   }
}

// Return mappihg mode or MAP_ERROR on error
MapMode MountBootDrive()
{
   FRESULT Err;
   DIR Dir;               /* Directory object */
   FILINFO Files[5];
   MapMode Mode[5];
   int NumFiles = 0;
   int BootFile = -1;
   MapMode Ret = MAP_ERROR;
   FIL *Fp = &FpArray[BOOT_FILE_INDEX];
   char *Filename;
   const char *Type;
   char Choice;
   int i;

   do {
      if((Err = f_opendir(&Dir,"")) != FR_OK) {
         ELOG("f_opendir failed: %d\n",Err);
         break;
      }
      for( ; ;) {
         Filename = Files[NumFiles].fname;
         Err = f_readdir(&Dir, &Files[NumFiles]);
         if(Err != FR_OK || !Filename[0]) {
            if(Err != FR_OK) {
               ELOG("f_readdir failed: %d\n",Err);
            }
            break;
         }
         if(strcmp(Filename,"DRIVEA.DSK") == 0) {
            Mode[NumFiles++] = MAP_Z80PACK;
         }
         else if(strcmp(Filename,"BOOT.DSK") == 0) {
            Mode[NumFiles++] = MAP_MULTICOMP;
         }
         else if(strcmp(Filename,"DUAL.DSK") == 0) {
            Mode[NumFiles++] = MAP_DUAL;
         }
         else if(strcmp(Filename,INIT_IMAGE_FILENAME) == 0) {
            Mode[NumFiles++] = MAP_NONE;
         }
      }
      f_closedir(&Dir);
      if(Err != FR_OK) {
         break;
      }

      LOG("NumFiles %d\n",NumFiles);
      if(NumFiles == 0) {
         ELOG("Error - boot file not found\n");
         break;
      }
      
      if(NumFiles == 1) {
         BootFile = 0;
         Ret = Mode[BootFile];
      }
      else if(NumFiles > 0) {
      // Ask user to select
         for( ; ; ) {
            ALOG_R("Boot modes:\n");
            ALOG_R("1: Only Z80pack disks\n");
            for(i = 0; i < NumFiles; i++) {
               switch(Mode[i]) {
                  case MAP_MULTICOMP:
                     Type = "Only Multicomp disks";
                     break;

                  case MAP_DUAL:
                     Type = "Both Z80pack and Multicomp disks";
                     break;

                  case MAP_NONE:
                     Type = "Z80 standalone program (no OS)";
                     break;

                  default:
                     ELOG("Internal error, on line %d\n",__LINE__);
                     break;
               }
               ALOG_R("%d: %s\n",i + 2,Type);
            }
            ALOG_R("\nSelect boot mode: ");

            while(!usb_kbd_testc()) {
               IdlePoll();
            }
            Choice = usb_kbd_getc();
            ALOG_R("%c\n",Choice);

            Choice -= '1';

            if(Choice == 0) {
               Ret = MAP_Z80PACK;
               break;
            }
            if(Choice > 0 && Choice <= NumFiles) {
               BootFile = Choice - 1;
               Ret = Mode[BootFile];
               break;
            }
            ALOG_R("Invaild option: please pick an option between 1 and %d\n",
                   NumFiles);
         }
      }
      
      if(BootFile >= 0) {
         if(Ret == MAP_NONE) {
            gBootImageLen = Files[BootFile].fsize;
            LOG("Set gBootImageLen to %d\n",gBootImageLen);
            break;
         }
         Filename = Files[BootFile].fname;
         LOG("Opening %s, Fp 0x%x\n",Filename,(unsigned int) Fp);
         if((Err = f_open(Fp,Filename,FA_READ)) != FR_OK) {
            ELOG("Couldn't open %s, %d\n",Filename,Err);
            Ret = MAP_ERROR;
            break;
         }
         LOG("%s opened successfully\n",Filename);
         if(Mode[BootFile] == MAP_Z80PACK) {
            gDisks[0].fp = Fp;
         }
         else {
            gSystemFp = Fp;
         }
      }
   } while(false);

   return Ret;
}

// Individual z80pack disk images: "driveX.dsk" where x= 'a' -> 'p'
// 
// To mount an Multicomp SD card image we need either a boot.dsk or a dual.dsk
// system disk.
// 
// When the boot disk is boot.dsk the entire Multicomp SD card image is
// mounted on CP/M drives A: to P:.
// 
// When the boot disk is dual.dsk the drive mappings are:
// 
// A: 8 MB hard disk image from Multicomp SD card image (*)
// B: 8 MB hard disk image from Multicomp SD card image
// C: 8 MB hard disk image from Multicomp SD card image
// D: 8 MB hard disk image from Multicomp SD card image
// E: 8 MB hard disk image from Multicomp SD card image
// F: 8 MB hard disk image from Multicomp SD card image
//
// G: 241k 8" SD floppy
// H: 241k 8" SD floppy
//
// I: 4 MB hard disk image using Udo Munk's z80pack format
// J: 4 MB hard disk image using Udo Munk's z80pack format
//
// (*) The system track from the SD card image is replaced by the 
//     I/O processor on the fly with data from the dual.dsk image.
// 
int MountCpmDrives()
{
   char *cp;
   char Drive;
   #define MAX_FILES 5
   FILINFO Files[MAX_FILES];
   int NumFiles = 0;
   char Choice = 0;
   FIL *Fp;
   FRESULT Err;
   int MultiCompDrives;
   char *Filename;
   DIR Dir;
   int i;
   int Ret = 1;   // Assume the worse
   struct dskdef *pDisk;

   do {
      gMountMode = MountBootDrive();
      LOG("gMountMode %d\n",gMountMode);
      if(gMountMode == MAP_ERROR || gMountMode == MAP_NONE) {
         ELOG("Couldn't determine mount mode\n");
         break;
      }
      if((Err = f_opendir(&Dir,"")) != FR_OK) {
         ELOG("f_opendir failed: %d\n",Err);
         break;
      }
      for(;;) {
         Filename = Files[NumFiles].fname;
         Err = f_readdir(&Dir, &Files[NumFiles]);
         if(Err != FR_OK || !Filename[0]) {
            break;
         }

         if(Filename[0] == '.' || Filename[0] == '_') {
         // Note: the filesystem is configured for 8.3 mode to save space
         // So leading dots which are illegal in 8.3 mode are filtered out
         // before we see them so we need to look check for '_' to ignore
         // actual files with a suffix of "._"
            LOG("Ignoring %s'\n",Filename);
            continue;
         }
         cp = Filename;
         while(*cp && *cp != '.') {
            cp++;
         }
         Drive = cp[-1];
         switch(gMountMode) {
            case MAP_Z80PACK:
               if(strstr(Filename,"DRIVE") != 0 && strstr(cp,".DSK") != 0 &&
                  Drive != 'G' && Drive != 'H')
               {
                  LOG("Filename: %s, drive '%c'\n",Filename,Drive);
                  MountCpmDrive(Files[NumFiles].fname,Files[NumFiles].fsize);
               }
               break;

            case MAP_MULTICOMP:
               if(strstr(cp,".IMG") != 0) {
               // Defer MultiComp images until later
                  if(NumFiles < MAX_FILES) {
                     NumFiles++;
                  }
               }
               break;

            case MAP_DUAL:
               Drive = Files[NumFiles].fname[5];

               if(strstr(cp,".DSK") != NULL && Drive >= 'G' && Drive <= 'J') {
                  LOG("Calling MountCpmDrive for %s\n",Files[NumFiles].fname);
                  MountCpmDrive(Files[NumFiles].fname,Files[NumFiles].fsize);
               }
               else if(strstr(cp,".IMG") != 0) {
               // Defer MultiComp images until later
                  if(NumFiles < MAX_FILES) {
                     NumFiles++;
                  }
               }
               break;
         }
      }
      f_closedir(&Dir);

      if(gMountMode == MAP_Z80PACK) {
      // Ignore Multicomp image files if the user selected z80pack only
         Ret = 0;
         break;
      }

      if(gMountMode != MAP_Z80PACK && NumFiles == 0) {
         ELOG("Error - no Multicomp image files found\n");
         break;
      }

      if(NumFiles == 1) {
         Choice = 0;
      }
      else {
      // Ask user to select
         for( ; ; ) {
            ALOG_R("Multicomp images:\n");
            for(i = 0; i < NumFiles; i++) {
               ALOG_R("%d: %s\n",i + 1, Files[i].fname);
            }
            ALOG_R("\nSelect image to mount: ");

            while(!usb_kbd_testc()) {
               IdlePoll();
            }
            Choice = usb_kbd_getc();
            ALOG_R("%c\n",Choice);
            Choice -= '1';
            if(Choice >= 0 && Choice < NumFiles) {
               break;
            }
            ALOG_R("Invaild option: please pick an option between 1 and %d\n",
                   NumFiles);
         }
      }

   // Mount the chosen Multicomp image
      Fp = &FpArray[gMountedDrives];
      Filename = Files[Choice].fname;

      if((Err = f_open(Fp,Filename,FA_READ | FA_WRITE)) != FR_OK) {
         ELOG("Couldn't open %s, %d\n",Filename,Err);
         break;
      }
      gMountedDrives++;

      MultiCompDrives = Files[Choice].fsize / MULTICOMP_DRIVE_SIZE;
      if(gMountMode == MAP_MULTICOMP) {
         if(MultiCompDrives > 16) {
            MultiCompDrives = 16;
         }
      }
      else {
         if(MultiCompDrives > 6) {
            MultiCompDrives = 6;
         }
      }

      pDisk = gDisks;
      for(i = 0; i < MultiCompDrives; i++) {
         pDisk->fp = Fp;
         pDisk->bMultiCompDrive = true;
         pDisk->sectors = 128;
         pDisk->tracks = 512;
         pDisk->Type = DSK_MULTICOMP_8MB;
         pDisk++;
      }
      Ret = 0;
   } while(false);

   ALOG_R("Mounted drives:\n");

   {
      bool TypeDone[NUM_DSK_TYPES];
      int j;

      memset(TypeDone,0,sizeof(TypeDone));

      for(i = 0; i < MAX_LOGICAL_DRIVES; i++) {
         if(!TypeDone[gDisks[i].Type]) {
            if(gDisks[i].Type == DSK_MULTICOMP_8MB) {
               if(gMountMode == MAP_MULTICOMP || gMountMode == MAP_DUAL) {
                  ListMountedDrives(gDisks[i].Type);
               }
            }
            else if(gMountMode == MAP_Z80PACK || gMountMode == MAP_DUAL) {
               ListMountedDrives(gDisks[i].Type);
            }
            TypeDone[gDisks[i].Type] = true;
         }
      }
   }
   #undef MAX_FILES

   return Ret;
}

void ListMountedDrives(DiskType Type)
{
   bool First = true;
   int i;
   for(i = 0; i < MAX_LOGICAL_DRIVES; i++) {
      if(gDisks[i].fp != NULL && gDisks[i].Type == Type) {
         if(First) {
            First = false;
            ALOG_R("%s: ",DiskTypeDesc[Type]);
         }
         else {
            ALOG_R(", ");
         }
         ALOG_R("%c:",'A' + i);
      }
   }
   if(!First) {
      ALOG_R("\n");
   }
}

// 
void DisplayString(const char *Msg,int Row,int Col)
{
   uint32_t *p = (uint32_t *) (VRAM_ADR + (Row * VT100_WIDTH * sizeof(uint32_t)));
   const char *cp = Msg;
   while(*cp) {
      *p++ = *cp++;
   }
}

/* 
 * Local Variables:
 * c-basic-offset: 3
 * End:
 */
