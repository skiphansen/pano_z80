/*-----------------------------------------------------------------------*/
/* Low level disk I/O module skeleton for FatFs     (C)ChaN, 2016        */
/*-----------------------------------------------------------------------*/
/* If a working storage control module is available, it should be        */
/* attached to the FatFs via a glue function rather than modifying it.   */
/* This is an example of glue functions to attach various exsisting      */
/* storage control modules to the FatFs module with a defined API.       */
/*-----------------------------------------------------------------------*/

#include "ff.h"         /* Obtains integer types */
#include "diskio.h"     /* Declarations of disk functions */

#include <stdint.h>
#include "string.h"
#include "usb.h"
#include "fastcode.h"

#define DEBUG_LOGGING
// #define VERBOSE_DEBUG_LOGGING
#define LOG_TO_SERIAL
#include "log.h"

/* Definitions of physical drive number for each drive */
#define DEV_USB      0  /* Map USB MSD to physical drive 0 */

static int init_finished = 0;
static block_dev_desc_t *msd;

/*
 * Disk cache with read-ahead.
 *
 * The upper 8 MB of the SDRAM hold copies of 4 KB pieces ("lines") of the USB
 * drive, aligned to 4 KB.  Reading a sector that is not there reads its whole
 * line, which takes one USB command like a single sector would.
 *
 * Writes always go to the drive at once and only update what is in the cache,
 * so the cache never holds anything that is not on the drive.
 *
 * The cache has 512 sets of 4 lines; the least recently used line of a set is
 * replaced.
 */
#ifndef CACHE_ADR
#define CACHE_ADR       0x0C800000u    /* flash_update.c uses 0x0C100000 up */
#endif
#define SECTOR_SIZE     512
#define LINE_SECTORS    8
#define CACHE_SETS      512
#define CACHE_WAYS      4
#define LINE_DATA(Set,Way) ((BYTE *) CACHE_ADR + \
   ((Set) * CACHE_WAYS + (Way)) * (LINE_SECTORS * SECTOR_SIZE))

static int gCacheOn;
static DWORD gCacheTag[CACHE_SETS][CACHE_WAYS];    /* line number + 1, 0: empty */
static DWORD gCacheUsed[CACHE_SETS][CACHE_WAYS];   /* gCacheClock at last use */
static DWORD gCacheClock;

/* Copy a sector.  memcpy() copies bytes, which takes longer than USB does. */
FASTCODE static void CopySector(void *To, const void *From)
{
   uint32_t *t = (uint32_t *) To;
   const uint32_t *f = (const uint32_t *) From;
   int i;

   if((((uintptr_t) To | (uintptr_t) From) & 3) != 0) {
      memcpy(To, From, SECTOR_SIZE);
      return;
   }
   for(i = 0; i < SECTOR_SIZE / 16; i++) {
      t[0] = f[0];
      t[1] = f[1];
      t[2] = f[2];
      t[3] = f[3];
      t += 4;
      f += 4;
   }
}

static void CacheInvalidate(void)
{
   memset(gCacheTag, 0, sizeof(gCacheTag));
}

/* Is the cache's memory really there, and separate from the memory that the
 * firmware uses?  Changes one address bit at a time, to find address lines
 * that do nothing. */
static int CacheMemoryOk(void)
{
   volatile uint32_t *Base = (volatile uint32_t *) CACHE_ADR;
   static volatile uint32_t Low;
   volatile uint32_t *Alias;
   uint32_t Words = CACHE_SETS * CACHE_WAYS * LINE_SECTORS * SECTOR_SIZE / 4;
   uint32_t Bit;

   /* the same address as Low, except for the address bit of the cache */
   Alias = Base + (((uintptr_t) &Low & (Words * 4 - 1)) >> 2);
   Low = 0x12345678;
   *Alias = 0xEDCBA987;
   if(Low != 0x12345678 || *Alias != 0xEDCBA987) {
      return 0;
   }

   Base[0] = 0x5AA5C33C;
   for(Bit = 1; Bit < Words; Bit <<= 1) {
      Base[Bit] = ~Bit;
   }
   for(Bit = 1; Bit < Words; Bit <<= 1) {
      if(Base[Bit] != ~Bit) {
         return 0;
      }
   }
   return Base[0] == 0x5AA5C33C && Low == 0x12345678;
}

/* The cached copy of a sector, or NULL */
FASTCODE static BYTE *CacheFind(DWORD Sector)
{
   DWORD Line = Sector / LINE_SECTORS;
   DWORD Set = Line % CACHE_SETS;
   int Way;

   for(Way = 0; Way < CACHE_WAYS; Way++) {
      if(gCacheTag[Set][Way] == Line + 1) {
         gCacheUsed[Set][Way] = ++gCacheClock;
         return LINE_DATA(Set, Way) + (Sector % LINE_SECTORS) * SECTOR_SIZE;
      }
   }
   return NULL;
}

/* Read the line of a sector into the cache.  Returns the copy of the sector,
 * or NULL if the line can't be read as a whole. */
static BYTE *CacheFill(DWORD Sector)
{
   DWORD Line = Sector / LINE_SECTORS;
   DWORD Set = Line % CACHE_SETS;
   DWORD First = Line * LINE_SECTORS;
   int Oldest = 0;
   int Way;

   if(First + LINE_SECTORS > msd->lba) {
      return NULL;      /* incomplete line at the end of the drive */
   }
   for(Way = 0; Way < CACHE_WAYS; Way++) {
      if(gCacheTag[Set][Way] == 0) {
         Oldest = Way;
         break;
      }
      if(gCacheUsed[Set][Way] < gCacheUsed[Set][Oldest]) {
         Oldest = Way;
      }
   }
   gCacheTag[Set][Oldest] = 0;
   if(msd->block_read(msd->dev, First, LINE_SECTORS, LINE_DATA(Set, Oldest)) !=
      LINE_SECTORS) {
      CacheInvalidate();
      return NULL;
   }
   gCacheTag[Set][Oldest] = Line + 1;
   gCacheUsed[Set][Oldest] = ++gCacheClock;
   return LINE_DATA(Set, Oldest) + (Sector % LINE_SECTORS) * SECTOR_SIZE;
}

/*-----------------------------------------------------------------------*/
/* Get Drive Status                                                      */
/*-----------------------------------------------------------------------*/

DSTATUS disk_status (
   BYTE pdrv      /* Physical drive nmuber to identify the drive */
)
{
   if ((pdrv == 0) && init_finished)
      return 0;
   else 
      return STA_NOINIT;
}



/*-----------------------------------------------------------------------*/
/* Inidialize a Drive                                                    */
/*-----------------------------------------------------------------------*/

DSTATUS disk_initialize (
   BYTE pdrv            /* Physical drive nmuber to identify the drive */
)
{
   DSTATUS stat;
   uint32_t devid;

   switch (pdrv) {
   case DEV_USB :
      if (init_finished) {
         return 0;
      }
      else {
         devid = usb_stor_scan(1);
         if (devid == -1) {
            return STA_NOINIT;
         }
         msd = usb_stor_get_dev(devid);
         init_finished = 1;
         CacheInvalidate();
         gCacheOn = msd->blksz == SECTOR_SIZE && CacheMemoryOk();
         if(!gCacheOn) {
            ELOG("Disk cache is off\n");
         }
      }
      return 0;
   }
   return STA_NOINIT;
}



/*-----------------------------------------------------------------------*/
/* Read Sector(s)                                                        */
/*-----------------------------------------------------------------------*/

DRESULT disk_read (
   BYTE pdrv,     /* Physical drive nmuber to identify the drive */
   BYTE *buff,    /* Data buffer to store read data */
   DWORD sector,  /* Start sector in LBA */
   UINT count     /* Number of sectors to read */
)
{
   int result;
   BYTE *Cached;

   switch (pdrv) {
   case DEV_USB :
      /* Larger reads (loading an update) gain nothing from the cache */
      while(gCacheOn && count > 0 && count <= LINE_SECTORS) {
         if((Cached = CacheFind(sector)) == NULL &&
            (Cached = CacheFill(sector)) == NULL) {
            break;      /* read the rest directly */
         }
         CopySector(buff, Cached);
         buff += SECTOR_SIZE;
         sector++;
         count--;
      }
      if(count == 0) {
         return RES_OK;
      }
      result = msd->block_read(msd->dev, sector, count, buff);
      if (result != count) {
         ELOG("block_read returned %d\n",result);
         return RES_NOTRDY;
      }
      else
         return RES_OK;
   }

   ELOG("Error - Device not DEV_USB\n");
   return RES_PARERR;
}



/*-----------------------------------------------------------------------*/
/* Write Sector(s)                                                       */
/*-----------------------------------------------------------------------*/

#if FF_FS_READONLY == 0
DRESULT disk_write (
                   BYTE pdrv,        /* Physical drive nmuber to identify the drive */
                   const BYTE *buff, /* Data to be written */
                   DWORD sector,     /* Start sector in LBA */
                   UINT count        /* Number of sectors to write */
                   )
{
   DRESULT Ret = RES_OK;
   int result = 0;

   VLOG("writing dev %d sector %d, count %d\n",msd->dev, sector, count);
   switch(pdrv) {
      case DEV_USB :
         result = msd->block_write(msd->dev, sector, count, buff);
         if(result != count) {
            ELOG("block_write returned %d\n",result);
            Ret = RES_NOTRDY;
            CacheInvalidate();   /* no telling what was written */
         }
         else if(gCacheOn) {
            for( ; count > 0; count--) {
               BYTE *Cached = CacheFind(sector++);
               if(Cached != NULL) {
                  CopySector(Cached, buff);
               }
               buff += SECTOR_SIZE;
            }
         }
         break;

      default:
         Ret = RES_PARERR;
         break;
   }

   if(Ret != RES_OK) {
      ELOG("result %d returning %d\n",result,Ret);
   }
   return Ret;
}
#endif


/*-----------------------------------------------------------------------*/
/* Miscellaneous Functions                                               */
/*-----------------------------------------------------------------------*/

DRESULT disk_ioctl(
   BYTE pdrv,     /* Physical drive nmuber (0..) */
   BYTE cmd,      /* Control code */
   void *buff     /* Buffer to send/receive control data */
)
{
   DRESULT res = RES_OK;
   int result;

   switch(pdrv) {
      case DEV_USB :
         switch(cmd) {
            case GET_SECTOR_COUNT:
               *(uint32_t *)buff = msd->lba;
               break;

            case GET_SECTOR_SIZE:
               *(uint32_t *)buff = msd->blksz;
               break;

            case CTRL_SYNC:   
            // nothing to do other than not returning an error!
               break;

            default:
               res = RES_NOTRDY;
               break;
         }
         break;

      default:
         res = RES_PARERR;
         break;
   }

   if(res != RES_OK) {
      ELOG("returning %d\n",res);
   }
   return res;
}

