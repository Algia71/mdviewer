/******************************************************************************
Module:  About.h
Notices: MD Viewer
Purpose: "About MD Viewer" box, opened from the system menu.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include "..\MdCore\MdCore.h"


///////////////////////////////////////////////////////////////////////////////


#define IDM_ABOUT   0x0010            // system menu command (low 4 bits free)

PCWSTR About_MenuText(void);          // "Informazioni su..." / "About..."
void   About_Show(HWND hwndOwner, const MDCONTEXT* pctx);


//////////////////////////////// End of File //////////////////////////////////
