/******************************************************************************
Module:  FindBar.h
Notices: MD Viewer
Purpose: The find bar: a small floating panel in the top right corner of the
         viewer (Ctrl+F) with the query, the match counter and the previous,
         next and close buttons. The panel is painted by the viewer into its
         back buffer; only the query box is a real (EDIT) child window.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include "..\MdCore\MdCore.h"


///////////////////////////////////////////////////////////////////////////////


#define IDC_FINDEDIT     100            // WM_COMMAND/EN_CHANGE: query changed

#define WM_APP_FIND      (WM_APP + 1)   // sent to the viewer, wParam:
#define FINDCMD_NEXT     1
#define FINDCMD_PREV     2
#define FINDCMD_CLOSE    3


BOOL FindBar_Create(HWND hwndParent);
void FindBar_Destroy(void);

void FindBar_Show(void);                // shows it, selects the query
void FindBar_Hide(void);
BOOL FindBar_IsVisible(void);
HWND FindBar_Edit(void);
void FindBar_GetQuery(PWSTR psz, int cch);
void FindBar_SetResult(int iCurrent, int cMatches);   // iCurrent: 0-based
int  FindBar_Bottom(void);              // client y below the panel, 0 if hidden

void FindBar_Layout(int cxClient, int nDpi);
void FindBar_Paint(HDC hdc, const MDCONTEXT* pctx);
HBRUSH FindBar_CtlColor(HDC hdc, const MDCONTEXT* pctx);

// Mouse, in client coordinates: TRUE when the find bar took the message
BOOL FindBar_HitTest(int x, int y);
BOOL FindBar_OnMouseMove(int x, int y);
BOOL FindBar_OnLButtonDown(int x, int y);
BOOL FindBar_OnLButtonUp(int x, int y);
void FindBar_OnCaptureLost(void);


//////////////////////////////// End of File //////////////////////////////////
