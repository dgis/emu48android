/*
 *   sdcard.c
 *
 *   This file is part of Emu48
 *
 *   Copyright (C) 2026 Eric Rechlin
 *
 */

//   The SD card of the 49g+/50g: a FAT16 image file (fat16.c) that the
//   selectors 60 to 66 of the Saturnator's BUSCC reach.  The firmware turns
//   a port path into a file name with 62, reads, writes and removes the file
//   with 60, lists a directory with 63, asks for the card with 64 and
//   formats it with 66.  The image is held open only while a selector runs,
//   with every sharing, and is mounted again when a host wrote to it in between.
//
//
//   Free software, under the terms of the GNU General Public License as
//   published by the Free Software Foundation: version 2 of the License, or
//   (at your option) any later version.  It comes without any warranty.
//

#include "pch.h"
#include "Emu48.h"
#include "ops.h"
#include "Opcodes.h"
#include "fat16.h"

#define w Chipset

#define PARAM_MAX 256							// the characters a path component holds
#define FILE_HEADER "HPHP49-X"					// what a written file holds before its object
#define PRO_DOCSTR 0x02A2C						// the prologues a path is made of
#define PRO_DOLIST 0x02A74
#define PRO_SEMI   0x0312B
#define PRO_DOIDNT 0x02E48
#define PRO_DOLAM  0x02E6D

// what another program may do with the image while it is open here
#define CARD_SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static HANDLE hRead = INVALID_HANDLE_VALUE;		// the image, from the start of a selector to its end
static HANDLE hWrite = INVALID_HANDLE_VALUE;	// and from its first write to its end
static BOOL bCardWritable;						// the file took writing when the document opened
static FILETIME ftCard;							// when the image was last written, as it was mounted
static TCHAR szCard[MAX_PATH];					// the image, as the document named it when the card was opened
static char szParam[PARAM_MAX + 1];				// the last component of a path: the parameter block

//
//   The image
//   --------
//
//   Nothing is held of the image between two selectors, so a mounting program
//   or another emulator can have it then.  For one selector the image is open
//   to read, and from its first write to write, with every sharing; at the end
//   what was written is flushed and both handles are closed.  A program that
//   holds the image against writing keeps the calculator from writing.
//

// Both calls return a low DWORD that can be all ones even on success.
static BOOL SeekBytes(HANDLE hCard, LARGE_INTEGER offset)
{
	SetLastError(NO_ERROR);
	return SetFilePointer(hCard,(LONG) offset.LowPart,&offset.HighPart,FILE_BEGIN)
		   != INVALID_SET_FILE_POINTER || GetLastError() == NO_ERROR;
}

static BOOL CardSize(HANDLE hCard, ULARGE_INTEGER *size)
{
	SetLastError(NO_ERROR);
	size->LowPart = GetFileSize(hCard,&size->HighPart);
	return size->LowPart != MAXDWORD || GetLastError() == NO_ERROR;
}

static BOOL CardSeek(HANDLE hCard, DWORD dwLba)
{
	LARGE_INTEGER li;

	li.QuadPart = (LONGLONG) dwLba * 512;
	return SeekBytes(hCard,li);
}

BOOL FatDiskRead(DWORD dwLba, LPBYTE pbySector)
{
	DWORD dwRead;

	// a read outside a selector opens the image here, until the end of the next one
	if (hRead == INVALID_HANDLE_VALUE && szCard[0] != 0)
		hRead = CreateFile(szCard,GENERIC_READ,CARD_SHARE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
	return hRead != INVALID_HANDLE_VALUE && CardSeek(hRead,dwLba)
		   && ReadFile(hRead,pbySector,512,&dwRead,NULL) && dwRead == 512;
}

BOOL FatDiskWrite(DWORD dwLba, const BYTE *pbySector)
{
	DWORD dwWritten;

	// the first write of a selector opens the image for writing
	if (hWrite == INVALID_HANDLE_VALUE)
	{
		if (!bCardWritable)
			return FALSE;
		hWrite = CreateFile(szCard,GENERIC_READ | GENERIC_WRITE,CARD_SHARE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
		if (hWrite == INVALID_HANDLE_VALUE)
			return FALSE;
	}
	return CardSeek(hWrite,dwLba) && WriteFile(hWrite,pbySector,512,&dwWritten,NULL) && dwWritten == 512;
}

// the volume at the start of the image, or in the partition of a 2 GB card;
// the time of the image is the one the mount holds
static BOOL CardMount(VOID)
{
	if (!FatMount(0) && !FatMount(2048))
		return FALSE;
	GetFileTime(hRead,NULL,NULL,&ftCard);
	return TRUE;
}

// the start of a selector: the image is opened to read, for as long as the selector runs
static VOID CardBegin(VOID)
{
	if (szCard[0] != 0)
		hRead = CreateFile(szCard,GENERIC_READ,CARD_SHARE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
	return;
}

// the end of a selector: what was written is flushed, the time of the image
// becomes the one of the mount, and nothing stays open
static VOID CardEnd(VOID)
{
	if (hWrite != INVALID_HANDLE_VALUE)
	{
		FlushFileBuffers(hWrite);
		CloseHandle(hWrite);
		hWrite = INVALID_HANDLE_VALUE;
	}
	if (hRead != INVALID_HANDLE_VALUE)
	{
		GetFileTime(hRead,NULL,NULL,&ftCard);
		CloseHandle(hRead);
		hRead = INVALID_HANDLE_VALUE;
	}
	return;
}

// what every selector needs first: the image of this selector, mounted as it
// is now, anew when a host wrote to it since the last time
static BOOL CardReady(VOID)
{
	FILETIME ft;

	if (hRead == INVALID_HANDLE_VALUE)
		return FALSE;
	return GetFileTime(hRead,NULL,NULL,&ft) && CompareFileTime(&ft,&ftCard) != 0 ? CardMount() : TRUE;
}

VOID SdCardClose(VOID)
{
	CardEnd();
	bCardWritable = FALSE;
	szCard[0] = 0;
	ZeroMemory(&ftCard,sizeof(ftCard));		// the next card is mounted at its first selector
	return;
}

// the card the document names: FALSE without a card, or when the file is none.
// It is looked at and let go; whether it takes writing is kept
BOOL SdCardOpen(VOID)
{
	ULARGE_INTEGER size;
	HANDLE h;
	BOOL bOK;

	SdCardClose();
	if (szSdFilename[0] == 0)
		return TRUE;
	lstrcpyn(szCard,szSdFilename,ARRAYSIZEOF(szCard));
	CardBegin();
	if (hRead == INVALID_HANDLE_VALUE)
	{
		szCard[0] = 0;
		return FALSE;
	}
	h = CreateFile(szCard,GENERIC_READ | GENERIC_WRITE,CARD_SHARE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
	bCardWritable = h != INVALID_HANDLE_VALUE;	// a read-only file is a protected card
	if (bCardWritable)
		CloseHandle(h);
	// 16 MB to 2 GB, whole megabytes, and a volume in it
	bOK = CardSize(hRead,&size) && size.HighPart == 0 && size.LowPart >= (16UL << 20)
		  && size.LowPart <= (2048UL << 20) && (size.LowPart & 0xFFFFF) == 0 && CardMount();
	CardEnd();
	if (!bOK)
		szCard[0] = 0;
	return bOK;
}

static DWORD Now(WORD *pwDate, WORD *pwTime);

// a new card of dwMb megabytes in a file that does not exist yet.  The
// document keeps the card it has: nothing stays open
BOOL SdCardCreate(LPCTSTR szFile, DWORD dwMb)
{
	LARGE_INTEGER li;
	BOOL bOK;

	SdCardClose();
	hWrite = CreateFile(szFile,GENERIC_READ | GENERIC_WRITE,CARD_SHARE,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
	if (hWrite == INVALID_HANDLE_VALUE)
		return FALSE;
	bCardWritable = TRUE;
	hRead = CreateFile(szFile,GENERIC_READ,CARD_SHARE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
	li.QuadPart = (LONGLONG) dwMb << 20;
	bOK = hRead != INVALID_HANDLE_VALUE && SeekBytes(hWrite,li)
		  && SetEndOfFile(hWrite) && FatFormat(dwMb,Now(NULL,NULL));
	if (!bOK)
	{
		CardEnd();
		bCardWritable = FALSE;
		DeleteFile(szFile);
		return FALSE;
	}
	SdCardClose();
	return TRUE;
}

//
//   The paths
//   ---------
//

static DWORD Peek5(DWORD dwAddr)
{
	BYTE by[5];

	Npeek(by,dwAddr,5);
	return Npack(by,5);
}

// n characters of Saturn memory as text into the parameter block
static VOID CopyName(DWORD dwAddr, DWORD n)
{
	BYTE by[2 * PARAM_MAX];
	DWORD i;

	if (n > PARAM_MAX)
		n = PARAM_MAX;
	Npeek(by,dwAddr,2 * n);
	for (i = 0; i < n; i++)
		szParam[i] = (char) (by[2 * i] | (by[2 * i + 1] << 4));
	szParam[n] = 0;
	return;
}

// The object at dwSrc as the Saturnator's path parser takes it (the handler of
// selector 62, and the write of ACCESSSD): the card goes to its root, then one
// component is read, a global name (its prologue, a byte of length, the
// characters) or a string (its prologue, its size, the characters); in a list the
// directories are entered as they come.  The component read is in the parameter
// block for the ACCESSSD that follows.
// Returns what the parser leaves in the carry: 0 for a file that exists and ends
// the path, 1 for a name without a file (one to write), for a directory that was
// entered (*pdwUsed then ends behind it), for anything that is not a path; 2
// without a card.  A local name or the end of a list gives 0 when bFlag is set
// (the ST bit the kernel passes), the end of a list also when a component of it
// was read and no directory entered.  With bCreate, the write of ACCESSSD, a
// name without a file is what is wanted and gives 0 too.
UINT SdCardPath(DWORD dwSrc, DWORD *pdwUsed, BOOL bFlag, BOOL bCreate)
{
	FAT16ENTRY entry;
	UINT nStatus = 1;
	BOOL bInList = FALSE, bStat = FALSE, bInDir = FALSE;

	*pdwUsed = 0;
	if (!CardReady() || !FatChdir("/"))
		return 2;
	for (;;)
	{
		DWORD dwPro = Peek5(dwSrc);
		DWORD n;

		if (dwPro == PRO_DOIDNT)			// a global name: a byte of length, the characters
		{
			BYTE by[2];

			Npeek(by,dwSrc + 5,2);
			n = by[0] | (by[1] << 4);
			CopyName(dwSrc + 7,n);
			n = 7 + 2 * n;
		}
		else
			if (dwPro == PRO_DOCSTR)		// a string: its size, the characters
			{
				n = (Peek5(dwSrc + 5) - 5) / 2;
				if (n > PARAM_MAX)				// the parser takes 256 characters of a string at most
					n = PARAM_MAX;
				CopyName(dwSrc + 10,n);
				n = 10 + 2 * n;
			}
			else
				if (dwPro == PRO_DOLIST)	// a list: its directories are entered as they come
				{
					bInList = TRUE;
					dwSrc += 5;
					*pdwUsed += 5;
					continue;
				}
				else
				{
					// a local name or the end of a list ends the path, anything else is none
					if (bFlag || (dwPro == PRO_SEMI && bStat && bInList && !bInDir))
						nStatus = 0;
					break;
				}
		dwSrc += n;							// the component is taken
		*pdwUsed += n;
		bStat = TRUE;
		if (!FatStat(szParam,&entry))		// no file of that name: one to write
		{
			if (bCreate && (!bInList || Peek5(dwSrc) == PRO_SEMI))
				nStatus = 0;
			break;
		}
		if (entry.byAttr & FAT16_DIR)			// a directory is entered; in a list the path goes on
		{
			if (!FatChdir(szParam))
				break;
			bInDir = TRUE;
			if (!bInList)
				break;
			continue;
		}
		if (bInList)							// a file ends the list: 0 when the list ends with it
		{
			if (Peek5(dwSrc) == PRO_SEMI)
				nStatus = 0;
			break;
		}
		nStatus = 0;							// a file that exists: the carry goes
		break;
	}
	return nStatus;
}

//
//   The selectors
//   -------------
//

// the date and time of a FAT entry, and the serial number of a volume
static DWORD Now(WORD *pwDate, WORD *pwTime)
{
	SYSTEMTIME st;
	DWORD dwDate, dwTime;

	GetLocalTime(&st);
	dwDate = ((DWORD) (st.wYear - 1980) << 9) | ((DWORD) st.wMonth << 5) | (DWORD) st.wDay;
	dwTime = ((DWORD) st.wHour << 11) | ((DWORD) st.wMinute << 5) | (DWORD) (st.wSecond / 2);
	if (pwDate != NULL)
		*pwDate = (WORD) dwDate;
	if (pwTime != NULL)
		*pwTime = (WORD) dwTime;
	return (dwDate << 16) | dwTime;
}

// nibbles to bytes, two of them each
static VOID Pack(LPBYTE pbyDst, const BYTE *pbyNib, DWORD dwBytes)
{
	DWORD i;

	for (i = 0; i < dwBytes; i++)
		pbyDst[i] = (BYTE) (pbyNib[2 * i] | (pbyNib[2 * i + 1] << 4));
	return;
}

// the type of a file's object: the prologue the Saturnator reads after the
// eight bytes of header, with the name and the code it lists the file under
typedef struct { DWORD dwPrologue; char szName[6]; BYTE byCode; } SDCARDTYPE;

static const SDCARDTYPE types[] =
{
	{0x02614,"INTG",1},		{0x0263A,"EREAL",1},	{0x02660,"ECPLX",2},	{0x02686,"MATRX",3},
	{0x026AC,"FLSHP",0xE},	{0x026FE,"MFONT",0x11},	{0x02911,"SB",0},		{0x02933,"REAL",1},
	{0x02955,"LREAL",1},	{0x02977,"CPLX",2},		{0x0299D,"LCPLX",2},	{0x029BF,"CHAR",4},
	{0x029E8,"ARRAY",3},	{0x02A0A,"LARRY",3},	{0x02A4E,"BIN",5},		{0x02A74,"LIST",6},
	{0x02A96,"HPDIR",7},	{0x02AB8,"ALG",8},		{0x02ADA,"UNIT",9},		{0x02AFC,"TAG",0x13},
	{0x02B1E,"GROB",0xA},	{0x02B40,"LIB",0xB},	{0x02B62,"BCKUP",0xC},	{0x02B88,"LBDAT",0xD},
	{0x02BAA,"EXPTR",0xD},	{0x02BCC,"FONT",0x11},	{0x02BEE,"AUNIT",0xD},	{0x02C10,"EXT1",0xD},
	{0x02D9D,"PROG",0xE},	{0x02DCC,"CODE",0x10},	{0x02E48,"GNAME",0xF},	{0x02E6D,"LNAME",0xF},
	{0x02E92,"XLIB",0xE}
};

static const SDCARDTYPE typeDir = {0,"DIR",7};			// a directory of the card
static const SDCARDTYPE typeString = {0,"STRNG",4};	// a file too short for a header, or of another prologue

// one entry of a listing: the 96 nibbles the Saturnator writes at D1[A], with
// the name under which the calculator knows the entry, NAME.EXT, the name of
// the type of its object in five characters, and a code for the type
static VOID ListRecord(LPBYTE pby, DWORD dwBase, DWORD dwIndex, const FAT16ENTRY *pEntry)
{
	const SDCARDTYPE *pType = &typeString;
	DWORD dwSize, dwPro, i, n;
	WORD wDate, wTime;
	int h;

	Now(&wDate,&wTime);
	dwSize = pEntry->dwSize * 2;				// the length in nibbles
	if (dwSize > 0x800000)
		dwSize = 0x800000 + (dwSize >> 10);
	if (pEntry->byAttr & FAT16_DIR)
		pType = &typeDir;						// a directory
	else
	{
		// the object of a file follows its header of eight bytes
		if ((h = FatOpen(pEntry->szShort,FALSE,wDate,wTime)) == 0)
		{
			BYTE pbyHead[11];
			INT nRead = FatRead(h,pbyHead,11);

			if (nRead >= 11)
			{
				LPBYTE p = pbyHead + 8;

				dwPro = (DWORD) (p[0] & 0xF) | ((DWORD) (p[0] >> 4) << 4) | ((DWORD) (p[1] & 0xF) << 8)
						| ((DWORD) (p[1] >> 4) << 12) | ((DWORD) (p[2] & 0xF) << 16);
				for (i = 0; i < ARRAYSIZEOF(types); i++)
				{
					if (types[i].dwPrologue == dwPro)
						pType = types + i;
				}
			}
			FatClose(h);
		}
	}
	ZeroMemory(pby,96);
	Nunpack(pby + 2,dwBase,5);
	Nunpack(pby + 7,dwIndex,5);
	Nunpack(pby + 12,dwIndex,5);
	Nunpack(pby + 17,dwSize,5);
	// the type in five characters, a blank where its name is shorter: the
	// firmware prints all five, and a zero as a black box
	for (i = 0; i < 5; i++)
		Nunpack(pby + 22 + 2 * i,(BYTE) (pType->szName[i] != 0 ? pType->szName[i] : ' '),2);
	Nunpack(pby + 32,pType->byCode,2);
	// the name, its length before it
	for (n = 0; n < 29 && pEntry->szShort[n] != 0; n++)
		Nunpack(pby + 36 + 2 * n,(BYTE) pEntry->szShort[n],2);
	Nunpack(pby + 34,n,2);
	return;
}

// the directory of the card as the Saturnator lists it: one entry of 96
// nibbles at D1[A] for each file and directory in it, without the entries
// for the directory itself and the one above.  B[A] is how many fit, D[A] is
// where the list starts; R3[A] is how many were written.
static VOID Listing(VOID)
{
	FAT16ENTRY entry;
	BYTE pby[96];
	DWORD dwMax = Npack(w.B,5), dwBase = Npack(w.D,5), dwIndex;

	w.carry = TRUE;
	if (!CardReady() || dwMax == 0)
		return;
	FatOpenDir();
	for (dwIndex = 0; dwIndex < dwMax && FatReadDir(&entry); dwIndex++)
	{
		ListRecord(pby,dwBase,dwIndex,&entry);
		Nwrite(pby,w.d1,96);
		w.d1 = (w.d1 + 96) & 0xFFFFF;
	}
	w.carry = FALSE;
	Nunpack(w.R3,dwIndex,5);
	return;
}

// PORTTAG: the first character at D1[A] names a port; A[A] gets its class
// and D1[A] moves past the tag
static VOID PortTag(VOID)
{
	static const char szTags[] = "H01R2EF3S";
	static const BYTE byCode[] = {0,1,1,1,2,2,3,4,4};
	BYTE by[2];
	UINT i;

	Npeek(by,w.d1,2);
	for (i = 0; i < ARRAYSIZEOF(byCode); i++)
	{
		if (szTags[i] == (char) (by[0] | (by[1] << 4)))
		{
			Nunpack(w.A,byCode[i],5);
			w.d1 = (w.d1 + 2 * ((BYTE) szTags[i] + 1U)) & 0xFFFFF;
			w.carry = FALSE;
			return;
		}
	}
	w.carry = TRUE;							// no tag
	return;
}

// ACCESSSD: P says what becomes of the file of the parameter block, as the
// Saturnator's table of P takes it: 3 reads the file into a temporary string,
// 5 leaves its length in A, 8 the free space of the card, 9 writes it and C
// removes it.  B[A] tells an error, 0 is none; P is 0 afterwards, the carry
// goes for a file that was read and stays for everything else, as on the card.
static VOID Access(VOID)
{
	BYTE byHeader[8] = {'H','P','H','P','4','9','-','X'};
	FAT16ENTRY entry;
	BYTE pby[512], pbyNib[1024];
	WORD wDate, wTime;
	DWORD dwAddr, dwSize, dwDone;
	INT n;
	int h;

	w.carry = TRUE;
	Now(&wDate,&wTime);
	switch (w.P)
	{
	case 3:									// the file as a string in a temporary
		if (!CardReady() || !FatStat(szParam,&entry) || (entry.byAttr & FAT16_DIR) != 0)
			break;
		if ((h = FatOpen(szParam,FALSE,wDate,wTime)) != 0)
			break;
		dwSize = entry.dwSize;
		dwAddr = RPL_CreateTemp(dwSize * 2 + 10,FALSE);
		if (dwAddr == 0)
		{
			FatClose(h);
			break;
		}
		Write5(dwAddr,PRO_DOCSTR);			// a string of the bytes of the file
		Write5(dwAddr + 5,dwSize * 2 + 5);
		for (dwDone = 0; dwDone < dwSize; dwDone += (DWORD) n)
		{
			DWORD i;

			n = FatRead(h,pby,512);
			if (n <= 0)
				break;
			for (i = 0; i < (DWORD) n; i++)	// a byte is two nibbles
			{
				pbyNib[2 * i] = (BYTE) (pby[i] & 0xF);
				pbyNib[2 * i + 1] = (BYTE) (pby[i] >> 4);
			}
			Nwrite(pbyNib,dwAddr + 10 + 2 * dwDone,2 * (UINT) n);
		}
		FatClose(h);
		w.carry = FALSE;
		Nunpack(w.R0,dwAddr,5);
		break;
	case 5:									// the length in bytes
		if (!CardReady() || !FatStat(szParam,&entry))
			break;
		Nunpack64(w.A,entry.dwSize,16);
		break;
	case 8:									// the free space in bytes
		if (!CardReady())
			break;
		Nunpack64(w.A,FatFreeClusters() * FatClusterBytes(),16);
		break;
	case 9:									// written: R0[A] the name, R1[A] the object, B[A] its nibbles
		{
			DWORD dwName = Npack(w.R0,5), dwSrc = Npack(w.R1,5);
			DWORD dwBytes = (Npack(w.B,5) + 1) / 2, dwUsed, dwFree;
			UINT nStatus = SdCardPath(dwName,&dwUsed,FALSE,TRUE);
			DWORD dwCode = 0xFFFFFFFF;		// -1: no name to write

			if (nStatus == 2)
				dwCode = 0xFFFFFFF6;			// -9: no card
			else
				if (nStatus == 0)
				{
				dwCode = 7;					// no room: the Saturnator's check, the free space against the object and 4 KB
				dwFree = FatFreeClusters() * FatClusterBytes();
				if (dwFree >= dwBytes + 0x1000 && (h = FatOpen(szParam,TRUE,wDate,wTime)) == 0)
					{
						dwCode = 0;
						if (FatWrite(h,byHeader,8) != 8)
							dwCode = 5;			// the card did not take it
						while (dwCode == 0 && dwBytes >= 512)
						{
							Npeek(pbyNib,dwSrc,1024);
							Pack(pby,pbyNib,512);
							if (FatWrite(h,pby,512) != 512)
								dwCode = 5;
							dwSrc += 1024;
							dwBytes -= 512;
						}
						if (dwCode == 0 && dwBytes != 0)
						{
							Npeek(pbyNib,dwSrc,2 * dwBytes);
							Pack(pby,pbyNib,dwBytes);
							if (FatWrite(h,pby,(int) dwBytes) != (int) dwBytes)
								dwCode = 5;
						}
						FatClose(h);
					}
				}
			Nunpack64(w.B,dwCode,16);
		}
		break;
	case 0xC:								// removed
		Nunpack64(w.B,CardReady() && FatRemove(szParam) ? 0 : 1,16);
		break;
	default:
		break;
	}
	// what the calculator wrote is no host write: CardEnd takes the time of the image
	w.P = 0;								// as on the card
	PCHANGED;
	return;
}

// FORMAT: the card empty again; C[A] tells the error, the carry that there is one
static VOID Format(VOID)
{
	ULARGE_INTEGER size;
	BOOL bOK = FALSE;

	w.carry = TRUE;
	if (CardReady() && CardSize(hRead,&size) && size.HighPart == 0)
	{
		bOK = bCardWritable && FatFormat(size.LowPart >> 20,Now(NULL,NULL));
	}
	Nunpack(w.C,bOK ? 0 : 1,5);
	w.carry = !bOK;
	return;
}

// what the Saturnator answers to the BUSCC selectors of the card
VOID SdSelector(UINT nSelector)
{
	DWORD dwUsed;
	UINT nStatus;

	CardBegin();
	switch (nSelector)
	{
	case 0x60:								// ACCESSSD
		Access();
		break;
	case 0x61:								// PORTTAG
		PortTag();
		break;
	case 0x62:								// a path: the parser's result in the carry, D1 after what it took
		nStatus = SdCardPath(w.d1,&dwUsed,(w.ST[0] & 2) != 0,FALSE);
		w.carry = nStatus != 0;
		if (nStatus != 2)
			w.d1 = (w.d1 + dwUsed) & 0xFFFFF;
		break;
	case 0x63:								// the listing of the directory
		Listing();
		break;
	case 0x64:								// a card is in
		w.carry = CardReady();
		break;
	case 0x65:								// a protected card
		w.carry = CardReady() && !bCardWritable;
		break;
	case 0x66:								// FORMAT
		Format();
		break;
	}
	CardEnd();
	return;
}
