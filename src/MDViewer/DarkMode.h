/******************************************************************************
Module:  DarkMode.h
Notices: MD Viewer
Purpose: Dark title bars, dark system menu and dark standard controls.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"


///////////////////////////////////////////////////////////////////////////////


void DarkMode_SetApp(BOOL fDark);                  // popup and system menus
void DarkMode_SetWindow(HWND hwnd, BOOL fDark);    // title bar
void DarkMode_SetControl(HWND hwndCtl, BOOL fDark);  // push buttons...


//////////////////////////////// End of File //////////////////////////////////
