/******************************************************************************
Module:  Print.h
Notices: MD Viewer
Purpose: Prints the document (Ctrl+P, or the system menu).
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include "..\MdCore\MdCore.h"
#include <commdlg.h>


///////////////////////////////////////////////////////////////////////////////


PCWSTR Print_MenuText(void);          // "Stampa..." / "Print...", with Ctrl+P

// The print dialog, then the document on the chosen printer
void Print_Show(HWND hwndOwner, PMDDOC pdoc, PCWSTR pszName);

// Prints the document on a printer DC (pszOutput: a file, or NULL; pRanges:
// NULL for all the pages). FALSE on failure, with GetLastError set.
BOOL Print_ToDC(HDC hdc, PMDDOC pdoc, PCWSTR pszName, PCWSTR pszOutput,
   const PRINTPAGERANGE* pRanges, int cRanges, int cCopies);


//////////////////////////////// End of File //////////////////////////////////
