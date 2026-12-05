//
//   fat16.c
//
//   A FAT16 volume with 512-byte sectors, as the SD card of the 49g+/50g
//   holds it: directories, files read and written a sector at a time, and
//   the empty volume a new card of 16 to 2048 MB is formatted with.  At
//   2048 MB the card is partitioned: the volume starts at sector 2048.
//
//   The volume is mounted once (FatMount); everything after it works on the
//   sectors through FatDiskRead and FatDiskWrite, one file open at a time,
//   while a listing of a directory is in progress or not.  The names of the
//   directory entries are the 11 bytes of FAT.  A long name next to an entry
//   is read; a name that does not fit the eleven bytes is written under a
//   short name made for it, with its long name before it, as a host writes them.
//
//
//   Free software, under the terms of the GNU General Public License as
//   published by the Free Software Foundation: version 2 of the License, or
//   (at your option) any later version.  It comes without any warranty.
//

#include "pch.h"
#include "fat16.h"

#define SECTOR 512
#define ENTRIES (SECTOR / 32)                  // directory entries a sector
#define LAST_CLUSTER 0xFFEF                    // the last cluster number of a chain
#define CHAIN_END 0xFFF8                       // from here a FAT entry ends a chain
#define LAST_VOLUME_CLUSTERS 0xFFF4            // the clusters that make it FAT16
#define FIRST_VOLUME_CLUSTERS 0xFF5            // and not FAT12
#define ATTR_LFN 0x0F                          // the attribute byte of a long name entry
#define ATTR_VOLID 0x08                        // and of a volume label
#define DELETED 0xE5
#define CLUSTER_OF(w) ((w) >= 2 && (w) <= LAST_CLUSTER)

typedef struct
{
   DWORD dwLba;                                // the sector the volume starts at
   DWORD dwFat;                                // the first sector of the first FAT
   DWORD dwRoot;                               // the first sector of the root directory
   DWORD dwData;                               // the first sector of the data area
   DWORD dwClusters;                           // data clusters of the volume
   DWORD dwFree;                               // clusters not in use
   DWORD dwDir;                                // the first cluster of the current directory, 0 for the root
   WORD wSectorsFat;
   WORD wSpc;                                  // sectors a cluster
   WORD wRootEntries;
   BYTE byFats;
   BYTE byMounted;
} FAT16;

typedef struct
{
   FAT16POS pos;                               // the entry of the file
   DWORD dwFirst;                              // the first cluster
   DWORD dwSize;                               // the length in bytes
   DWORD dwPos;                                // the next byte to read or write
   DWORD dwCluster;                            // the cluster dwPos is in
   WORD wDate;                                 // the modification date and time
   WORD wTime;
   BOOL bWrite;
   BOOL bOpen;
} FILE16;

static FAT16 fs;                               // the volume
static FAT16POS posList;                       // the directory being listed
static FILE16 file;                            // the file that is open

#define RD16(p) ((WORD) ((p)[0] | ((p)[1] << 8)))
#define RD32(p) ((DWORD) (p)[0] | ((DWORD) (p)[1] << 8) | ((DWORD) (p)[2] << 16) | ((DWORD) (p)[3] << 24))
#define WR16(p, w) ((p)[0] = (BYTE) (w), (p)[1] = (BYTE) ((w) >> 8))
#define WR32(p, d) ((p)[0] = (BYTE) (d), (p)[1] = (BYTE) ((d) >> 8), (p)[2] = (BYTE) ((d) >> 16), (p)[3] = (BYTE) ((d) >> 24))

// one sector of the volume
static BOOL Xfer(DWORD dwSector, LPBYTE pbyBuf, BOOL bWrite)
{
   dwSector += fs.dwLba;
   return bWrite ? FatDiskWrite(dwSector, pbyBuf) : FatDiskRead(dwSector, pbyBuf);
}

static DWORD LbaOf(DWORD dwCluster)
{
   return fs.dwData + (dwCluster - 2) * fs.wSpc;
}

static WORD FatGet(DWORD dwCluster)
{
   BYTE pby[SECTOR];
   DWORD dwEntry = dwCluster & (SECTOR / 2 - 1);

   if (!Xfer(fs.dwFat + (dwCluster >> 8), pby, FALSE))
      return CHAIN_END;
   return RD16(pby + 2 * dwEntry);
}

// the entry in every FAT
static BOOL FatPut(DWORD dwCluster, WORD wValue)
{
   BYTE pby[SECTOR];
   DWORD dwEntry = dwCluster & (SECTOR / 2 - 1);
   UINT i;

   for (i = 0; i < fs.byFats; i++)
   {
      DWORD dwSector = fs.dwFat + i * fs.wSectorsFat + (dwCluster >> 8);

      if (!Xfer(dwSector, pby, FALSE))
         return FALSE;
      WR16(pby + 2 * dwEntry, wValue);
      if (!Xfer(dwSector, pby, TRUE))
         return FALSE;
   }
   return TRUE;
}

static BOOL CountFree(VOID)
{
   BYTE pby[SECTOR];
   DWORD dwSector, dwEntry;

   fs.dwFree = 0;
   for (dwSector = 0; dwSector < fs.wSectorsFat; dwSector++)
   {
      if (!Xfer(fs.dwFat + dwSector, pby, FALSE))
         return FALSE;
      for (dwEntry = 0; dwEntry < SECTOR / 2 && (dwSector << 8) + dwEntry < fs.dwClusters + 2; dwEntry++)
      {
         if ((dwSector != 0 || dwEntry >= 2) && RD16(pby + 2 * dwEntry) == 0)
            fs.dwFree++;
      }
   }
   return TRUE;
}

// the first free cluster, its sectors cleared; 0 when the volume is full
static DWORD Allocate(VOID)
{
   BYTE pby[SECTOR];
   DWORD dwSector, dwEntry, dwCluster;

   if (fs.dwFree == 0)
      return 0;
   for (dwSector = 0; dwSector < fs.wSectorsFat; dwSector++)
   {
      if (!Xfer(fs.dwFat + dwSector, pby, FALSE))
         return 0;
      for (dwEntry = 0; dwEntry < SECTOR / 2 && (dwSector << 8) + dwEntry < fs.dwClusters + 2; dwEntry++)
      {
         if ((dwSector == 0 && dwEntry < 2) || RD16(pby + 2 * dwEntry) != 0)
            continue;
         dwCluster = (dwSector << 8) + dwEntry;
         if (!FatPut(dwCluster, 0xFFFF))
            return 0;
         fs.dwFree--;
         ZeroMemory(pby, SECTOR);
         for (dwEntry = 0; dwEntry < fs.wSpc; dwEntry++)
         {
            if (!Xfer(LbaOf(dwCluster) + dwEntry, pby, TRUE))
               return 0;
         }
         return dwCluster;
      }
   }
   return 0;
}

static BOOL FreeChain(DWORD dwCluster)
{
   DWORD dwLeft = fs.dwClusters;

   while (CLUSTER_OF(dwCluster))
   {
      WORD wNext = FatGet(dwCluster);

      if (dwLeft-- == 0 || !FatPut(dwCluster, 0))
         return FALSE;
      fs.dwFree++;
      dwCluster = wNext;
   }
   return TRUE;
}

static BOOL ReadBoot(DWORD dwLba)
{
   BYTE pby[SECTOR];
   DWORD dwTotal;
   WORD wReserved, wFat, wRootEntries;

   if (!FatDiskRead(dwLba, pby))
      return FALSE;
   dwTotal = RD16(pby + 19);
   if (dwTotal == 0)
      dwTotal = RD32(pby + 32);
   wReserved = RD16(pby + 14);
   wFat = RD16(pby + 22);
   wRootEntries = RD16(pby + 17);
   if (RD16(pby + 11) != SECTOR || pby[13] == 0 || (pby[13] & (pby[13] - 1)) != 0
       || wReserved == 0 || pby[16] == 0 || wFat == 0 || wRootEntries == 0 || (wRootEntries & (ENTRIES - 1)) != 0
       || pby[510] != 0x55 || pby[511] != 0xAA)
      return FALSE;
   fs.dwLba = dwLba;
   fs.wSpc = pby[13];
   fs.wRootEntries = wRootEntries;
   fs.wSectorsFat = wFat;
   fs.byFats = pby[16];
   fs.dwFat = wReserved;
   fs.dwRoot = fs.dwFat + fs.byFats * wFat;
   fs.dwData = fs.dwRoot + wRootEntries / ENTRIES;
   if (dwTotal <= fs.dwData)
      return FALSE;
   fs.dwClusters = (dwTotal - fs.dwData) / fs.wSpc;
   return fs.dwClusters >= FIRST_VOLUME_CLUSTERS && fs.dwClusters <= LAST_VOLUME_CLUSTERS;
}

// the directory dwIndex names, with the sector it is in read into pbyBuf:
// where the entry is in the sector, -1 past the last entry
static INT DirEntry(const FAT16POS *pPos, DWORD dwIndex, LPBYTE pbyBuf, DWORD *pdwSector)
{
   DWORD dwCluster = pPos->dwFirst;

   if (dwCluster == 0)
   {
      if (dwIndex >= fs.wRootEntries)
         return -1;
      *pdwSector = fs.dwRoot + dwIndex / ENTRIES;
   }
   else
   {
      DWORD dwEntries = fs.wSpc * ENTRIES;

      while (dwIndex >= dwEntries)
      {
         dwCluster = FatGet(dwCluster);
         if (!CLUSTER_OF(dwCluster))
            return -1;
         dwIndex -= dwEntries;
      }
      *pdwSector = LbaOf(dwCluster) + dwIndex / ENTRIES;
   }
   if (!Xfer(*pdwSector, pbyBuf, FALSE))
      return -1;
   return (dwIndex % ENTRIES) * 32;
}

static BOOL DirWrite(const FAT16POS *pPos, DWORD dwIndex, const BYTE *pbyEntry)
{
   BYTE pby[SECTOR];
   DWORD dwSector;
   INT nOff = DirEntry(pPos, dwIndex, pby, &dwSector);

   if (nOff < 0)
      return FALSE;
   CopyMemory(pby + nOff, pbyEntry, 32);
   return Xfer(dwSector, pby, TRUE);
}

static BOOL IsUsed(const BYTE *pbyEntry)
{
   return pbyEntry[0] != 0x00 && pbyEntry[0] != DELETED
          && (pbyEntry[11] & (ATTR_LFN | ATTR_VOLID)) == 0;
}

// the 11 bytes of a directory entry for a name in upper case: 1 when the
// name fits, 0 when only a shorter one would (the characters are allowed),
// -1 for no name at all
static INT Name83(const char *szName, LPBYTE pbyName)
{
   INT i, nDot = -1;

   for (i = 0; szName[i] != 0; i++)
   {
      char c = szName[i];

      if (c == '.')
      {
         if (nDot >= 0)
            return -1;
         nDot = i;
      }
      else
      {
         if (c < ' ' || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return -1;
      }
   }
   if (i == 0 || (nDot < 0 && i > 8) || (nDot == 0 || (nDot >= 0 && (nDot > 8 || i - nDot > 4))))
      return (i == 0 || nDot == 0) ? -1 : 0;
   FillMemory(pbyName, 11, ' ');
   for (i = 0; szName[i] != 0; i++)
   {
      char c = szName[i];

      if (i == nDot)
         continue;
      if (c >= 'a' && c <= 'z')
         c -= 'a' - 'A';
      pbyName[nDot >= 0 && i > nDot ? 8 + i - nDot - 1 : i] = (BYTE) c;
   }
   return 1;
}

// FALSE when szName cannot name a file: nothing, more than 255 characters, a
// dot or a space at the end, or a character no name of a volume may hold
static BOOL LongNameOK(const char *szName)
{
   UINT i;

   for (i = 0; i < 255 && szName[i] != 0; i++)
   {
      char c = szName[i];

      if (c < ' ' || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
         return FALSE;
   }
   return i != 0 && szName[i] == 0 && szName[i - 1] != '.' && szName[i - 1] != ' ';
}

static UINT TextLen(const char *szName)
{
   UINT i;

   for (i = 0; szName[i] != 0; i++)
      ;
   return i;
}

// the characters a short name is made of: those of the long name but the
// space, the dot and +,;=[]; a character outside ASCII becomes _
static char ShortChar(char c)
{
   if ((BYTE) c > 0x7E)
      return '_';
   if (c >= 'a' && c <= 'z')
      return (char) (c - ('a' - 'A'));
   return c;
}

static BOOL ShortKept(char c)
{
   return c > ' ' && c != '.' && c != '+' && c != ',' && c != ';' && c != '=' && c != '[' && c != ']';
}

// the NAME.EXT of a name that does not fit one, as Windows makes it: the
// characters a short name keeps, without the dots, as the basis, cut at its
// end for ~ and the number dwTail; up to three characters after the last dot
// as the extension, unless the name starts with that dot.  FALSE for a tail
// too long to fit
static BOOL ShortName(const char *szName, DWORD dwTail, LPBYTE pbyName)
{
   char szBasis[256], szExt[4], szTail[9];
   DWORD dwDigits = 1, dwKeep, dwValue = dwTail;
   UINT i, n, nLen = TextLen(szName), nDot = nLen, nBasis = 0, nExt = 0;
   BOOL bExt;

   for (i = 0; i < nLen; i++)
      if (szName[i] == '.')
         nDot = i;
   bExt = nDot != 0 && nDot < nLen;
   for (i = 0; i < (bExt ? nDot : nLen); i++)
   {
      if (ShortKept(szName[i]))
         szBasis[nBasis++] = ShortChar(szName[i]);
   }
   for (i = bExt ? nDot + 1 : nLen; szName[i] != 0 && nExt < 3; i++)
   {
      if (ShortKept(szName[i]))
         szExt[nExt++] = ShortChar(szName[i]);
   }
   for (; dwValue >= 10; dwValue /= 10)
      dwDigits++;                              // the digits of the tail
   if (dwDigits > 7)
      return FALSE;
   szTail[0] = '~';
   szTail[dwDigits + 1] = 0;
   for (n = dwDigits; n >= 1; n--)
   {
      szTail[n] = (char) ('0' + dwTail % 10);
      dwTail /= 10;
   }
   dwKeep = 8 - dwDigits - 1;                  // what the basis keeps before the tail
   if (nBasis < dwKeep)
      dwKeep = nBasis;
   FillMemory(pbyName, 11, ' ');
   for (i = 0; i < dwKeep; i++)
      pbyName[i] = (BYTE) szBasis[i];
   CopyMemory(pbyName + dwKeep, szTail, dwDigits + 1);
   for (i = 0; i < nExt; i++)
      pbyName[8 + i] = (BYTE) szExt[i];
   if (nBasis == 0 && nExt == 0)
      pbyName[0] = '_';                        // nothing to make a name of
   return TRUE;
}

// the name of an entry as text, NAME.EXT without the padding
static VOID NameOfEntry(const BYTE *pbyEntry, char *szName)
{
   UINT i, n = 0;

   for (i = 0; i < 8 && pbyEntry[i] != ' '; i++)
      szName[n++] = (char) pbyEntry[i];
   if (pbyEntry[8] != ' ')
   {
      szName[n++] = '.';
      for (i = 8; i < 11 && pbyEntry[i] != ' '; i++)
         szName[n++] = (char) pbyEntry[i];
   }
   szName[n] = 0;
}

static BOOL SameName(const char *szA, const char *szB)
{
   while (*szA != 0 && *szB != 0)
   {
      char a = *szA++, b = *szB++;

      if (a >= 'a' && a <= 'z')
         a -= 'a' - 'A';
      if (b >= 'a' && b <= 'z')
         b -= 'a' - 'A';
      if (a != b)
         return FALSE;
   }
   return *szA == 0 && *szB == 0;
}

// where the 13 characters of an entry of a long name lie
static const BYTE byOffset[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};

// the long name the entries before dwIndex hold for it, when they do: its
// parts lie before the short entry, the first characters nearest to it
static BOOL LongName(const FAT16POS *pPos, DWORD dwIndex, char *szName)
{
   BYTE pby[SECTOR];
   DWORD dwSector, dwPart;
   UINT k;

   for (dwPart = 1; dwPart * 13 < FAT16_NAME; dwPart++)
   {
      INT nOff;

      if (dwIndex < dwPart)
         return FALSE;
      nOff = DirEntry(pPos, dwIndex - dwPart, pby, &dwSector);
      if (nOff < 0 || pby[nOff + 11] != ATTR_LFN || (pby[nOff] & 0x3FUL) != dwPart || (pby[nOff] & 0x80) != 0)
         return FALSE;
      for (k = 0; k < 13; k++)
      {
         WORD wChar = RD16(pby + nOff + byOffset[k]);

         szName[(dwPart - 1) * 13 + k] = wChar == 0 || wChar == 0xFFFF ? 0 : wChar < 0x80 ? (char) wChar : '?';
      }
      // the last part has bit 6
      if (pby[nOff] & 0x40)
      {
         szName[dwPart * 13] = 0;
         return szName[0] != 0;
      }
   }
   return FALSE;
}

static VOID FillEntry(const FAT16POS *pPos, DWORD dwIndex, const BYTE *pbyEntry, FAT16ENTRY *pEntry)
{
   pEntry->byAttr = pbyEntry[11];
   pEntry->dwCluster = RD16(pbyEntry + 26);
   pEntry->dwSize = RD32(pbyEntry + 28);
   NameOfEntry(pbyEntry, pEntry->szShort);
   if (!LongName(pPos, dwIndex, pEntry->szName))
      NameOfEntry(pbyEntry, pEntry->szName);
}

// the entry szName names in the directory, by its 11 bytes or by its long name
static BOOL DirFind(const FAT16POS *pPos, const char *szName, FAT16POS *pAt, LPBYTE pbyEntry)
{
   BYTE pby[SECTOR], pbyName[11];
   char szLong[FAT16_NAME];
   DWORD dwSector, dwIndex;
   INT nFit = Name83(szName, pbyName);

   if (nFit < 0 && !LongNameOK(szName))        // by its long name only, if at all
      return FALSE;
   for (dwIndex = 0; ; dwIndex++)
   {
      INT nOff = DirEntry(pPos, dwIndex, pby, &dwSector);
      BOOL bHit;

      if (nOff < 0 || pby[nOff] == 0x00)
         return FALSE;
      if (!IsUsed(pby + nOff))
         continue;
      // the short name, or the long name a host wrote next to it
      bHit = (nFit == 1 && memcmp(pby + nOff, pbyName, 11) == 0)
             || (LongName(pPos, dwIndex, szLong) && SameName(szLong, szName));
      if (bHit)
      {
         *pAt = *pPos;
         pAt->dwIndex = dwIndex;
         CopyMemory(pbyEntry, pby + nOff, 32);
         return TRUE;
      }
   }
}

// n entries of the directory in a row that are free, a new cluster at the end
// of a full one; dwIndex the first of them
static BOOL DirFreeRun(FAT16POS *pPos, DWORD *pdwIndex, UINT n)
{
   BYTE pby[SECTOR];
   DWORD dwSector, dwIndex, dwStart = 0, dwRun = 0, dwCluster, dwNew;
   INT nOff;

   for (dwIndex = 0; (nOff = DirEntry(pPos, dwIndex, pby, &dwSector)) >= 0; dwIndex++)
   {
      if (pby[nOff] != 0x00 && pby[nOff] != DELETED)
      {
         dwRun = 0;
         continue;
      }
      if (dwRun++ == 0)
         dwStart = dwIndex;
      if (dwRun == n)
      {
         *pdwIndex = dwStart;
         return TRUE;
      }
   }
   if (!CLUSTER_OF(pPos->dwFirst))
      return FALSE;
   for (dwCluster = pPos->dwFirst; CLUSTER_OF(FatGet(dwCluster)); dwCluster = FatGet(dwCluster))
      ;
   dwNew = Allocate();
   if (dwNew == 0 || !FatPut(dwCluster, (WORD) dwNew))
      return FALSE;
   // the new cluster is clear: a run at the end of the old last one goes on into it
   if (dwRun == 0)
      dwStart = dwIndex;
   *pdwIndex = dwStart;
   return TRUE;
}

// the nParts entries of the long name szName before the short entry at
// dwIndex + nParts: the last part first, the checksum of the short name in
// each.  The short name is made here, the first of its tails that the
// directory does not hold yet, in pbyName.  FALSE when it cannot be
static BOOL PutLongName(const FAT16POS *pPos, DWORD dwIndex, const char *szName, UINT nParts, LPBYTE pbyName)
{
   BYTE pby[32], bySum = 0;
   char szShort[13];
   FAT16POS at;
   DWORD dwTail, i;
   UINT k, n, nLen = TextLen(szName);

   for (dwTail = 1; dwTail < 10000000; dwTail++)
   {
      if (!ShortName(szName, dwTail, pbyName))
         return FALSE;
      NameOfEntry(pbyName, szShort);
      if (!DirFind(pPos, szShort, &at, pby))
         break;
   }
   if (dwTail == 10000000)
      return FALSE;
   for (i = 0; i < 11; i++)
      bySum = (BYTE) (((bySum & 1) << 7) + (bySum >> 1) + pbyName[i]);
   for (k = nParts; k >= 1; k--)
   {
      ZeroMemory(pby, sizeof(pby));
      pby[0] = (BYTE) (k | (k == nParts ? 0x40 : 0));
      pby[11] = ATTR_LFN;
      pby[13] = bySum;
      for (n = 0; n < 13; n++)
      {
         WORD wChar = (k - 1) * 13 + n < nLen ? (BYTE) szName[(k - 1) * 13 + n] : (k - 1) * 13 + n == nLen ? 0 : 0xFFFF;

         pby[byOffset[n]] = (BYTE) wChar;
         pby[byOffset[n] + 1] = (BYTE) (wChar >> 8);
      }
      if (!DirWrite(pPos, dwIndex + (nParts - k), pby))
         return FALSE;
   }
   return TRUE;
}

//
//   The volume
//

BOOL FatMount(DWORD dwLba)
{
   fs.byMounted = FALSE;
   file.bOpen = FALSE;
   if (!ReadBoot(dwLba) || !CountFree())
      return FALSE;
   fs.dwDir = 0;
   fs.byMounted = TRUE;
   return TRUE;
}

// a card of dwMb megabytes: where its volume starts, the sectors a cluster and of a FAT
static DWORD Geometry(DWORD dwMb, LPWORD pwSpc, LPWORD pwFat)
{
   DWORD dwLba = dwMb == 2048 ? 2048 : 0;
   DWORD dwTotal = dwMb * (1048576 / SECTOR) - dwLba;
   DWORD dwFat = 1, dwClusters;

   // one reserved sector, 512 root entries (32 sectors) and two FATs
   *pwSpc = dwMb <= 128 ? 4 : dwMb == 256 ? 8 : dwMb == 512 ? 16 : dwMb == 1024 ? 32 : 64;
   for (;;)
   {
      DWORD dwNeed;

      dwClusters = (dwTotal - 33 - 2 * dwFat) / *pwSpc;
      dwNeed = ((dwClusters + 2) * 2 + SECTOR - 1) / SECTOR;
      if (dwNeed == dwFat)
         break;
      dwFat = dwNeed;
   }
   *pwFat = (WORD) dwFat;
   return dwLba;
}

BOOL FatFormat(DWORD dwMb, DWORD dwSerial)
{
   BYTE pby[SECTOR];
   DWORD dwLba, dwTotal, dwSector;
   WORD wFat, wSpc;

   if (dwMb < 16 || dwMb > 2048 || (dwMb & (dwMb - 1)) != 0)
      return FALSE;
   dwLba = Geometry(dwMb, &wSpc, &wFat);
   dwTotal = dwMb * (1048576 / SECTOR) - dwLba;
   ZeroMemory(pby, SECTOR);
   if (dwLba != 0)
   {
      // the partition table: one partition of the type FAT16, from sector 2048
      pby[447] = 0xFE;
      pby[448] = pby[449] = 0xFF;
      pby[450] = 0x06;
      pby[451] = 0xFE;
      pby[452] = pby[453] = 0xFF;
      WR32(pby + 454, dwLba);
      WR32(pby + 458, dwTotal);
      pby[510] = 0x55;
      pby[511] = 0xAA;
      if (!FatDiskWrite(0, pby))
         return FALSE;
      ZeroMemory(pby, SECTOR);
   }
   // the boot sector of the volume
   pby[0] = 0xEB;
   pby[1] = 0x3C;
   pby[2] = 0x90;
   CopyMemory(pby + 3, "MSDOS5.0", 8);
   WR16(pby + 11, SECTOR);
   pby[13] = (BYTE) wSpc;
   WR16(pby + 14, 1);
   pby[16] = 2;
   WR16(pby + 17, 512);
   WR16(pby + 19, dwTotal < 0x10000 ? (WORD) dwTotal : 0);
   pby[21] = 0xF8;                         // the medium descriptor
   WR16(pby + 22, wFat);
   WR16(pby + 24, 63);                     // sectors a track
   WR16(pby + 26, 16);                     // heads
   WR32(pby + 28, dwLba);                  // the sectors before the volume
   WR32(pby + 32, dwTotal);
   pby[36] = 0x80;                         // a hard disk
   pby[38] = 0x29;                         // the extended boot signature
   WR32(pby + 39, dwSerial);
   CopyMemory(pby + 54, "FAT16   ", 8);
   pby[510] = 0x55;
   pby[511] = 0xAA;
   if (!FatDiskWrite(dwLba, pby))
      return FALSE;
   // both FATs hold the medium descriptor and the end of a chain; the root directory is empty
   ZeroMemory(pby, SECTOR);
   pby[0] = 0xF8;
   pby[1] = pby[2] = pby[3] = 0xFF;
   if (!FatDiskWrite(dwLba + 1, pby) || !FatDiskWrite(dwLba + 1 + wFat, pby))
      return FALSE;
   pby[0] = pby[1] = pby[2] = pby[3] = 0;
   for (dwSector = 2; dwSector < (DWORD) (33 + 2 * wFat); dwSector++)
   {
      if (dwSector == (DWORD) wFat + 1)
         continue;
      if (!FatDiskWrite(dwLba + dwSector, pby))
         return FALSE;
   }
   return FatMount(dwLba);
}

//
//   Directories
//

DWORD FatFreeClusters(VOID)
{
   return fs.dwFree;
}

DWORD FatClusterBytes(VOID)
{
   return (DWORD) fs.wSpc * SECTOR;
}

VOID FatRootDir(VOID)
{
   fs.dwDir = 0;
}

// the directory above the current one: its entry "..", the root for the root
static BOOL DirUp(VOID)
{
   FAT16POS pos;
   BYTE pby[SECTOR];
   DWORD dwSector;

   if (fs.dwDir == 0)
      return TRUE;
   pos.dwFirst = fs.dwDir;
   if (DirEntry(&pos, 1, pby, &dwSector) != 32 || memcmp(pby + 32, "..         ", 11) != 0)
      return FALSE;
   fs.dwDir = RD16(pby + 32 + 26);
   return TRUE;
}

BOOL FatChdir(const char *szName)
{
   FAT16ENTRY entry;

   if (!fs.byMounted || file.bOpen)
      return FALSE;
   if (szName[0] == 0 || (szName[0] == '/' && szName[1] == 0))
   {
      fs.dwDir = 0;
      return TRUE;
   }
   // the directory itself, and the one above it
   if (szName[0] == '.' && (szName[1] == 0 || (szName[1] == '.' && szName[2] == 0)))
      return szName[1] == 0 || DirUp();
   if (!FatStat(szName, &entry) || (entry.byAttr & FAT16_DIR) == 0)
      return FALSE;
   fs.dwDir = entry.dwCluster;
   return TRUE;
}

BOOL FatStat(const char *szName, FAT16ENTRY *pEntry)
{
   FAT16POS pos, at;
   BYTE pby[SECTOR];

   if (!fs.byMounted)
      return FALSE;
   pos.dwFirst = fs.dwDir;
   pos.dwIndex = 0;
   if (!DirFind(&pos, szName, &at, pby))
      return FALSE;
   FillEntry(&pos, at.dwIndex, pby, pEntry);
   return TRUE;
}

VOID FatOpenDir(VOID)
{
   posList.dwFirst = fs.dwDir;
   posList.dwIndex = 0;
}

BOOL FatReadDir(FAT16ENTRY *pEntry)
{
   BYTE pby[SECTOR];
   DWORD dwSector;
   char szName[13];
   INT nOff;

   if (!fs.byMounted)
      return FALSE;
   do
   {
      nOff = DirEntry(&posList, posList.dwIndex, pby, &dwSector);
      if (nOff < 0 || pby[nOff] == 0x00)
         return FALSE;
      posList.dwIndex++;
      NameOfEntry(pby + nOff, szName);
   }
   // the directory itself and the one above it are not listed
   while (!IsUsed(pby + nOff) || szName[0] == '.');
   FillEntry(&posList, posList.dwIndex - 1, pby + nOff, pEntry);
   return TRUE;
}

//
//   Files
//

// a file of the current directory to read, or to write from its start: created
// when there is none, under the eleven bytes of its name when it fits them, else
// under a short name made for it with its long name in front of the entry
int FatOpen(const char *szName, BOOL bWrite, WORD wDate, WORD wTime)
{
   FAT16POS pos, at;
   BYTE pby[SECTOR], pbyName[11];
   DWORD dwIndex;
   INT nFit = Name83(szName, pbyName);
   UINT nParts;

   // a file is found by the eleven bytes of its name or by its long name
   if (!fs.byMounted || file.bOpen || !LongNameOK(szName))
      return -1;
   pos.dwFirst = fs.dwDir;
   pos.dwIndex = 0;
   if (DirFind(&pos, szName, &at, pby))
   {
      if (pby[11] & FAT16_DIR)
         return -1;
      if (!bWrite)
      {
         file.dwFirst = RD16(pby + 26);
         file.dwSize = RD32(pby + 28);
         goto opened;
      }
      // the old contents go
      if (!FreeChain(RD16(pby + 26)))
         return -1;
   }
   else
   {
      if (!bWrite)
         return -1;
      nParts = nFit == 1 ? 0 : (TextLen(szName) + 12) / 13;
      if (!DirFreeRun(&pos, &dwIndex, nParts + 1))
         return -1;
      if (nParts != 0 && !PutLongName(&pos, dwIndex, szName, nParts, pbyName))
         return -1;
      at = pos;
      at.dwIndex = dwIndex + nParts;
      ZeroMemory(pby, 32);
      CopyMemory(pby, pbyName, 11);
   }
   // the entry of the new file: empty, until the file is closed
   pby[11] = 0x20;
   WR16(pby + 14, wTime);
   WR16(pby + 16, wDate);
   WR16(pby + 18, wDate);
   WR16(pby + 26, 0);
   WR32(pby + 28, 0);
   if (!DirWrite(&at, at.dwIndex, pby))
      return -1;
   file.dwFirst = 0;
   file.dwSize = 0;
   file.dwCluster = 0;
   file.bWrite = TRUE;
   goto ready;

opened:
   file.dwCluster = file.dwFirst;
   file.bWrite = FALSE;
ready:
   file.pos = at;
   file.dwPos = 0;
   file.wDate = wDate;
   file.wTime = wTime;
   file.bOpen = TRUE;
   return 0;
}

// the sector dwPos is in, from the start of its cluster
static DWORD SectorOf(VOID)
{
   return LbaOf(file.dwCluster) + (file.dwPos / SECTOR) % fs.wSpc;
}

int FatRead(int nFile, LPBYTE pbyBuf, int nLength)
{
   BYTE pby[SECTOR];
   DWORD dwDone = 0;

   if (!file.bOpen || nFile != 0 || file.bWrite || nLength < 0)
      return -1;
   if ((DWORD) nLength > file.dwSize - file.dwPos)
      nLength = (int) (file.dwSize - file.dwPos);
   while (nLength > 0)
   {
      DWORD dwOff = file.dwPos % SECTOR;
      DWORD dwChunk = SECTOR - dwOff;

      if (dwChunk > (DWORD) nLength)
         dwChunk = (DWORD) nLength;
      if (!Xfer(SectorOf(), pby, FALSE))
         break;
      CopyMemory(pbyBuf + dwDone, pby + dwOff, dwChunk);
      file.dwPos += dwChunk;
      dwDone += dwChunk;
      nLength -= (int) dwChunk;
      // the chain goes on with the next cluster at every boundary
      if (file.dwPos % (fs.wSpc * SECTOR) == 0)
      {
         DWORD dwNext = FatGet(file.dwCluster);

         if (!CLUSTER_OF(dwNext))
            break;
         file.dwCluster = dwNext;
      }
   }
   return (int) dwDone;
}

int FatWrite(int nFile, const BYTE *pbyBuf, int nLength)
{
   BYTE pby[SECTOR];
   DWORD dwDone = 0;

   if (!file.bOpen || nFile != 0 || !file.bWrite || nLength < 0)
      return -1;
   while (nLength > 0)
   {
      DWORD dwOff = file.dwPos % SECTOR;
      DWORD dwChunk = SECTOR - dwOff;

      // the first cluster of the file, then a new one at the end of every cluster
      if (file.dwPos % (fs.wSpc * SECTOR) == 0)
      {
         DWORD dwCluster = file.dwPos == 0 ? file.dwFirst : FatGet(file.dwCluster);

         if (!CLUSTER_OF(dwCluster))
         {
            dwCluster = Allocate();
            if (dwCluster == 0)
               break;
            if (file.dwPos == 0)
               file.dwFirst = dwCluster;
            else
               if (!FatPut(file.dwCluster, (WORD) dwCluster))
                  break;
         }
         file.dwCluster = dwCluster;
      }
      if (dwChunk > (DWORD) nLength)
         dwChunk = (DWORD) nLength;
      // the rest of a sector that is not filled stays as it is
      if (dwChunk < SECTOR && !Xfer(SectorOf(), pby, FALSE))
         break;
      CopyMemory(pby + dwOff, pbyBuf + dwDone, dwChunk);
      if (!Xfer(SectorOf(), pby, TRUE))
         break;
      file.dwPos += dwChunk;
      dwDone += dwChunk;
      nLength -= (int) dwChunk;
   }
   if (file.dwPos > file.dwSize)
      file.dwSize = file.dwPos;
   return (int) dwDone;
}

// the length, the first cluster and the time of a written file go to its entry
BOOL FatClose(int nFile)
{
   BYTE pby[SECTOR];
   DWORD dwSector;
   INT nOff;

   if (!file.bOpen || nFile != 0)
      return FALSE;
   file.bOpen = FALSE;
   if (!file.bWrite)
      return TRUE;
   nOff = DirEntry(&file.pos, file.pos.dwIndex, pby, &dwSector);
   if (nOff < 0)
      return FALSE;
   WR16(pby + nOff + 22, file.wTime);
   WR16(pby + nOff + 24, file.wDate);
   WR16(pby + nOff + 26, (WORD) file.dwFirst);
   WR32(pby + nOff + 28, file.dwSize);
   return Xfer(dwSector, pby, TRUE);
}

BOOL FatRemove(const char *szName)
{
   FAT16POS pos, at;
   BYTE pby[SECTOR];
   DWORD dwSector, dwIndex;
   BOOL bOK = TRUE;

   if (!fs.byMounted || file.bOpen || !LongNameOK(szName))
      return FALSE;
   pos.dwFirst = fs.dwDir;
   pos.dwIndex = 0;
   if (!DirFind(&pos, szName, &at, pby) || (pby[11] & FAT16_DIR) != 0)
      return FALSE;
   FreeChain(RD16(pby + 26));
   // the entry, and the entries of its long name before it, are deleted
   for (dwIndex = at.dwIndex + 1; dwIndex-- > 0;)
   {
      INT nOff = DirEntry(&pos, dwIndex, pby, &dwSector);

      if (nOff < 0)
         break;
      if (dwIndex != at.dwIndex && (pby[nOff + 11] != ATTR_LFN || pby[nOff] == DELETED))
         break;
      pby[nOff] = DELETED;
      bOK = Xfer(dwSector, pby, TRUE) && bOK;
   }
   return bOK;
}
