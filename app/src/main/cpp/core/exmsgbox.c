/*
 *   exmsgbox.c
 *
 *   This file is part of Emu48
 *
 *   Copyright (C) 2026 Christoph Gieﬂelink
 *
 */
#include "pch.h"
#include "Emu48.h"

static __declspec(thread) HHOOK hMsgBoxHook;

//################
//#
//#    Application centered MessageBox Helper Tool
//#
//################

static LRESULT CALLBACK AppMsgBoxHookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
	if (nCode == HCBT_ACTIVATE)
	{
		HWND hwndMsgBox = (HWND)wParam;
		HWND hwndParent = GetParent(hwndMsgBox);

		if (hwndParent != NULL)
		{
			RECT rcParent, rcMsgBox;
			GetWindowRect(hwndParent, &rcParent);
			GetWindowRect(hwndMsgBox, &rcMsgBox);
			{
				const INT nParentWidth  = rcParent.right - rcParent.left;
				const INT nParentHeight = rcParent.bottom - rcParent.top;
				const INT nMsgBoxWidth  = rcMsgBox.right - rcMsgBox.left;
				const INT nMsgBoxHeight = rcMsgBox.bottom - rcMsgBox.top;

				// calculate new center position
				INT nPosX = rcParent.left + (nParentWidth - nMsgBoxWidth) / 2;
				INT nPosY = rcParent.top + (nParentHeight - nMsgBoxHeight) / 2;

				// make sure that the MessageBox is inside the screen area
				const INT nScreenWidth  = GetSystemMetrics(SM_CXSCREEN);
				const INT nScreenHeight = GetSystemMetrics(SM_CYSCREEN);
				if (nPosX < 0) nPosX = 0;
				if (nPosY < 0) nPosY = 0;
				if (nPosX + nMsgBoxWidth > nScreenWidth)   nPosX = nScreenWidth - nMsgBoxWidth;
				if (nPosY + nMsgBoxHeight > nScreenHeight) nPosY = nScreenHeight - nMsgBoxHeight;

				// move MessageBox
				SetWindowPos(hwndMsgBox, NULL, nPosX, nPosY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
			}
		}

		// disable hook
		UnhookWindowsHookEx(hMsgBoxHook);
	}
	return CallNextHookEx(hMsgBoxHook, nCode, wParam, lParam);
}

int AppMessageBox(HWND hwndParent, LPCTSTR lpText, LPCTSTR lpCaption, UINT uType)
{
	hMsgBoxHook = SetWindowsHookEx(WH_CBT, AppMsgBoxHookProc, NULL, GetCurrentThreadId());
	return MessageBox(hwndParent, lpText, lpCaption, uType);
}
