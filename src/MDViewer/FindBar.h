/******************************************************************************
Module:  FindBar.h
Notices: MD Viewer
Purpose: The find bar: a small floating panel in the top right corner of a
         document (Ctrl+F) with the query, the match counter and the previous,
         next and close buttons. The panel is painted by the view into its
         back buffer; only the query box is a real (EDIT) child window.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include "..\MdCore\MdCore.h"


///////////////////////////////////////////////////////////////////////////////


#define IDC_FINDEDIT     100            // WM_COMMAND/EN_CHANGE: query changed

#define WM_APP_FIND      (WM_APP + 1)   // sent to the view, wParam:
#define FINDCMD_NEXT     1
#define FINDCMD_PREV     2
#define FINDCMD_CLOSE    3

#define FINDBTN_NONE     0
#define FINDBTN_PREV     1
#define FINDBTN_NEXT     2
#define FINDBTN_CLOSE    3
#define FINDBTN_COUNT    4


typedef struct {
   HWND     hwndParent, hwndEdit;
   BOOL     fVisible;
   BOOL     fEditFocus;                 // the query box had the focus last
   int      nDpi, cxClient;
   HFONT    hfontText, hfontGlyph, hfontGlyphSmall;
   int      cyText;
   RECT     rc;                         // the panel (client coordinates)
   RECT     rcIcon, rcEdit, rcCount, rcDivider;
   RECT     arcBtn[FINDBTN_COUNT];
   int      iHot, iPressed;             // FINDBTN_*
   int      iCurrent, cMatches;
   WCHAR    szCount[32];
   HBRUSH   hbrEdit;
   COLORREF crEdit;
} FINDBAR, *PFINDBAR;


BOOL FindBar_Create(PFINDBAR pfb, HWND hwndParent);
void FindBar_Destroy(PFINDBAR pfb);

void FindBar_Show(PFINDBAR pfb);        // shows it, selects the query
void FindBar_Hide(PFINDBAR pfb);
BOOL FindBar_IsVisible(PFINDBAR pfb);
HWND FindBar_Edit(PFINDBAR pfb);
void FindBar_GetQuery(PFINDBAR pfb, PWSTR psz, int cch);
// iCurrent: 0-based
void FindBar_SetResult(PFINDBAR pfb, int iCurrent, int cMatches);
// Client y below the panel, 0 if hidden
int  FindBar_Bottom(PFINDBAR pfb);

void FindBar_Layout(PFINDBAR pfb, int cxClient, int nDpi);
void FindBar_Paint(PFINDBAR pfb, HDC hdc, const MDCONTEXT* pctx);
HBRUSH FindBar_CtlColor(PFINDBAR pfb, HDC hdc, const MDCONTEXT* pctx);

// Mouse, in client coordinates: TRUE when the find bar took the message
BOOL FindBar_HitTest(PFINDBAR pfb, int x, int y);
BOOL FindBar_OnMouseMove(PFINDBAR pfb, int x, int y);
BOOL FindBar_OnLButtonDown(PFINDBAR pfb, int x, int y);
BOOL FindBar_OnLButtonUp(PFINDBAR pfb, int x, int y);
void FindBar_OnCaptureLost(PFINDBAR pfb);


//////////////////////////////// End of File //////////////////////////////////
