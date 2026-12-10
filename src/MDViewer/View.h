/******************************************************************************
Module:  View.h
Notices: MD Viewer
Purpose: A view: the child window that shows one document, with everything
         that belongs to it (scroll position, zoom, selection, find bar,
         Back/Forward history). Each tab of a frame window holds one view.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include "..\MdCore\MdCore.h"


///////////////////////////////////////////////////////////////////////////////


typedef struct VIEW VIEW, *PVIEW;

// A document and a place in it
typedef struct {
   WCHAR szPath[MAX_PATH];             // "" for the welcome page
   int   nOrdinal, nPermille;          // anchor of the top of the view; -1: top
} VIEWPLACE, *PVIEWPLACE;

#define IDM_CTX_FIRST    201           // WM_COMMAND: context menu commands
#define IDM_CTX_LAST     210


BOOL  View_RegisterClass(HINSTANCE hinst);

// A new view is hidden and empty: its document loads when it is first shown
PVIEW View_Create(HWND hwndFrame, const VIEWPLACE* pvp, PCWSTR pszFragment);
PVIEW View_Duplicate(PVIEW pv);        // same document, place and history
void  View_Destroy(PVIEW pv);
HWND  View_Hwnd(PVIEW pv);
PCWSTR View_Path(PVIEW pv);            // "" for the welcome page
void  View_GetPlace(PVIEW pv, PVIEWPLACE pvp);
const MDCONTEXT* View_Context(PVIEW pv);

// Shows the view at a place of its frame, or only moves it there; hiding
// frees what a hidden view does not need
void  View_Show(PVIEW pv, const RECT* prc);
void  View_Hide(PVIEW pv);
BOOL  View_IsSlow(PVIEW pv);           // showing it will load a big file
void  View_SetFocus(PVIEW pv);

// Opens a file in this view, optionally scrolled to a heading
void  View_Open(PVIEW pv, PCWSTR pszPath, PCWSTR pszFragment, BOOL fHistory);

// Back and Forward along the links that were followed
BOOL  View_HasHistory(PVIEW pv, BOOL fBack);
void  View_GoHistory(PVIEW pv, BOOL fBack);
void  View_ApplyTheme(PVIEW pv, BOOL fDark);
void  View_SetDpi(PVIEW pv, int nDpi);


//////////////////////////////// End of File //////////////////////////////////
