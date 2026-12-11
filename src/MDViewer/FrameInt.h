/******************************************************************************
Module:  FrameInt.h
Notices: MD Viewer
Purpose: What the modules of the frame share: Frame.c (the window and its
         tabs), TabStrip.c (how the title bar looks) and TabDrag.c (dragging
         tabs).
******************************************************************************/


#pragma once

#include "Frame.h"


///////////////////////////////////////////////////////////////////////////////


typedef struct {
   PVIEW  pv;
   int    xTo, cxTo;                   // place in the row of tabs
   double x, cx;                       // where it is drawn, on its way there
   WCHAR  szName[MAX_PATH];
   WCHAR  szFolder[MAX_PATH];          // told apart from the same name, or ""
} TAB, *PTAB;

typedef struct FRAME FRAME, *PFRAME;

struct FRAME {
   PFRAME pNext;                       // all the frames, the last used first
   HWND   hwnd, hwndTip;
   int    nDpi;
   BOOL   fActive;                     // the active window

   PTAB   pTabs;                       // process heap
   int    cTabs, cTabsMax;
   int    iActive;                     // -1 only while there are no tabs
   int    cOpened;                     // tabs opened behind the active one

   // Tab strip (TabStrip.c), in client coordinates
   int    cx, cy;                      // the client area
   int    yTab, cyStrip;               // top of the tabs, bottom of the strip
   int    xIcon;
   int    xRow, cxRow;                 // the room for the row of tabs
   int    cxTab;
   int    cxFrozen;                    // width kept while the mouse closes tabs
   double dScroll;                     // of the row, when the tabs are too many
   int    nScrollTo, nScrollMax;
   double xNew;                        // the "+" button
   int    xNewTo;
   BOOL   fAnimating;
   LARGE_INTEGER liLast;
   HFONT  hfontText, hfontGlyph, hfontSmall;
   HICON  hicon;

   // Mouse
   int    nHot, iHot;                  // PART_*, tab
   int    nPressed, iPressed;
   int    iMiddle;                     // tab under the pressed middle button
   POINT  ptDown;
   BOOL   fTrackLeave, fTrackNcLeave;
   PVIEW  pvDragged;                   // its tab follows the mouse
};


///////////////////////////////////////////////////////////////////////////////
// TabStrip.c


#define TIMER_STRIP      1
#define TAB_MAX          220           // widest tab, at 96 DPI

#define PART_NONE        0
#define PART_CAPTION     1             // free space: moves the window
#define PART_ICON        2             // system menu
#define PART_TAB         3
#define PART_TABCLOSE    4
#define PART_NEW         5
#define PART_MIN         6             // in this order on the right
#define PART_MAX         7
#define PART_CLOSE       8
#define PART_BACK        9             // in this order on the left
#define PART_FORWARD     10

int  Frame_Dpi(PFRAME pf, int n);
void TabStrip_CreateFonts(PFRAME pf);
void TabStrip_FreeFonts(PFRAME pf);
void TabStrip_Layout(PFRAME pf, BOOL fAnimate);
void TabStrip_Reveal(PFRAME pf, int iTab);       // scrolls the row to a tab
void TabStrip_ScrollBy(PFRAME pf, int dx);
void TabStrip_Animate(PFRAME pf);                // TIMER_STRIP
int  TabStrip_HitTest(PFRAME pf, int x, int y, int* piTab);
void TabStrip_TabRect(PFRAME pf, int iTab, RECT* prc);
void TabStrip_PartRect(PFRAME pf, int nPart, RECT* prc);  // Back, Forward, "+"
void TabStrip_Invalidate(PFRAME pf);
void TabStrip_Paint(PFRAME pf, HDC hdc);


///////////////////////////////////////////////////////////////////////////////
// Frame.c


PFRAME Frame_First(void);
PFRAME Frame_FromHwnd(HWND hwnd);      // NULL if it is not a frame
PFRAME Frame_FromView(PVIEW pv, int* piTab);
PFRAME Frame_Create(void);             // hidden, without tabs
// Places a new frame like pfLike or, without it, where the last window was
// closed; returns how to show it
int    Frame_PlaceWindow(PFRAME pf, PFRAME pfLike);

// Moves a view to a tab of a frame (not yet active), or out of it
BOOL   Frame_AttachView(PFRAME pf, PVIEW pv, int iTab);
void   Frame_DetachView(PFRAME pf, int iTab);
void   Frame_MoveTab(PFRAME pf, int iFrom, int iTo);
void   Frame_Activate(PFRAME pf, int iTab);
void   Frame_ToFront(PFRAME pf);


///////////////////////////////////////////////////////////////////////////////
// TabDrag.c


// The mouse, pressed on a tab at ptDown, starts dragging it: returns when it
// is dropped (pf may be gone). Screen coordinates.
void   TabDrag_Run(PFRAME pf, int iTab, POINT ptDown, POINT ptNow);
BOOL   TabDrag_IsActive(void);
void   TabDrag_OnMoving(HWND hwnd);    // WM_MOVING of a frame


///////////////////////////////////////////////////////////////////////////////
// Session.c


void   Session_Restore(void);          // at the start; kept from then on
void   Session_Changed(void);          // saved a moment later
void   Session_OnClosing(void);        // WM_CLOSE of a frame
void   Session_OnClose(PFRAME pf);     // WM_DESTROY of a frame
void   Session_OnEnd(void);            // Windows ends: saved, nothing after


//////////////////////////////// End of File //////////////////////////////////
