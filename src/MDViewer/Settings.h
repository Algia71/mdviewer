/******************************************************************************
Module:  Settings.h
Notices: MD Viewer
Purpose: Program name, per-user settings (HKCU\Software\MDViewer) and the
         list of the recently opened files. The session is in Session.c.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"


///////////////////////////////////////////////////////////////////////////////


#define APP_NAME         L"MD Viewer"

// cl /DMDVIEWER_TEST: a build that never meets the installed program. It has
// its own settings, windows and instance, and leaves the file association
// alone.
#ifdef MDVIEWER_TEST
#define APP_ID           L"MDViewer-test"
#else
#define APP_ID           L"MDViewer"
#endif

#define REG_SETTINGS     L"Software\\" APP_ID

BOOL  IsItalian(void);                 // the Windows display language

DWORD Settings_GetDword(PCWSTR pszName, DWORD dwDefault);
void  Settings_SetDword(PCWSTR pszName, DWORD dw);


///////////////////////////////////////////////////////////////////////////////
// Recently opened files: full paths, the most recent first


void Recent_Add(PCWSTR pszPath);       // puts a file at the top of the list
void Recent_Remove(PCWSTR pszPath);
// The "Recent files" section of the welcome page (process heap), or NULL
// when the list is empty
PWSTR Recent_Markdown(void);


//////////////////////////////// End of File //////////////////////////////////
