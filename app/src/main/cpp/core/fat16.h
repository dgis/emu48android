//
//   fat16.h
//
//   A FAT16 volume with 512-byte sectors: the file system of the SD card of
//   the 49g+/50g (SDCARD.C).  FAT16.C reads and writes the sectors through
//   FatDiskRead and FatDiskWrite and needs nothing else of the emulator.
//
//
//   Free software, under the terms of the GNU General Public License as
//   published by the Free Software Foundation: version 2 of the License, or
//   (at your option) any later version.  It comes without any warranty.
//

#if !defined _FAT16_H
#define _FAT16_H

#define FAT16_NAME 64                           // the characters a name of the listing holds

typedef struct
{
   DWORD dwFirst;                              // the first cluster of the directory, 0 for the root
   DWORD dwIndex;                              // the entry, from 0
} FAT16POS;

typedef struct
{
   char szName[FAT16_NAME];                    // the long name of the entry, else NAME.EXT
   char szShort[13];                           // NAME.EXT as the entry holds it: the name a calculator lists
   BYTE byAttr;                                // the attribute byte of the entry
   DWORD dwSize;                               // the length in bytes
   DWORD dwCluster;                            // the first cluster
} FAT16ENTRY;

#define FAT16_DIR      0x10                    // the attribute of a directory

// what the volume is on: one sector, read or written
BOOL FatDiskRead(DWORD dwLba, LPBYTE pbySector);
BOOL FatDiskWrite(DWORD dwLba, const BYTE *pbySector);

BOOL FatMount(DWORD dwLba);                    // the volume that starts at the sector
BOOL FatFormat(DWORD dwMb, DWORD dwSerial);    // a new empty volume over a card of dwMb megabytes, mounted
DWORD FatFreeClusters(VOID);                   // the clusters not in use
DWORD FatClusterBytes(VOID);                  // the bytes a cluster holds
VOID FatRootDir(VOID);                         // the root directory is the current one
BOOL FatChdir(const char *szName);             // a directory of the current directory
BOOL FatStat(const char *szName, FAT16ENTRY *pEntry);
int FatOpen(const char *szName, BOOL bWrite, WORD wDate, WORD wTime);
int FatRead(int nFile, LPBYTE pbyBuf, int nLength);
int FatWrite(int nFile, const BYTE *pbyBuf, int nLength);
BOOL FatClose(int nFile);
BOOL FatRemove(const char *szName);
VOID FatOpenDir(VOID);                         // the current directory, to list it
BOOL FatReadDir(FAT16ENTRY *pEntry);           // the next entry, FALSE after the last one

#endif
