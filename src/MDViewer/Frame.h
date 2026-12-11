/******************************************************************************
Module:  Frame.h
Notices: MD Viewer
Purpose: The frame: a top-level window with its tabs in the title bar, each
         one holding a view. All the frames of a process share one thread,
         so a tab (its view) can move from one to another.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include "View.h"


///////////////////////////////////////////////////////////////////////////////


BOOL Frame_Init(HINSTANCE hinst);             // classes, theme, accelerators
BOOL Frame_TranslateMessage(MSG* pmsg);       // the tab keys

// The start of the program. With fSession, the windows and tabs that were
// open when it last ended come back first (and this process keeps the session
// from now on), then the files. A new window with the welcome page if that
// leaves nothing to show.
void Frame_Start(PCWSTR pszzFiles, BOOL fSession);

// Opens files in tabs (full paths, each one ending with a 0, then a final 0)
// of the window used last, or shows the tab that already has the file. With
// no file: a new window with the welcome page.
void Frame_OpenFiles(PCWSTR pszzFiles);
BOOL Frame_Any(void);                         // is any window open?

// The windows' theme
BOOL Frame_IsDark(void);
void Frame_ToggleTheme(void);                 // light <-> dark, remembered


///////////////////////////////////////////////////////////////////////////////
// What a view asks of its frame


void Frame_OnViewChanged(PVIEW pv);           // its file or its history
void Frame_OpenTab(PVIEW pvFrom, PCWSTR pszPath, PCWSTR pszFragment);
void Frame_OpenWindow(PVIEW pvFrom, PCWSTR pszPath, PCWSTR pszFragment);


//////////////////////////////// End of File //////////////////////////////////
