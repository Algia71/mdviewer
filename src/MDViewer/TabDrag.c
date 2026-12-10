/******************************************************************************
Module:  TabDrag.c
Notices: MD Viewer
Purpose: Dragging a tab with the mouse, as in a web browser. Along the tabs
         it changes place with the others. Away from them it becomes a
         window under the mouse, which docks into the tabs of any MD Viewer
         window it is dragged over, and so on until the button is released.
         Esc puts the tab back where it was.

         The only tab of a window drags the whole window. While a window
         follows the mouse Windows moves it, so it also snaps to the edges
         of the screen.
******************************************************************************/


#include "FrameInt.h"
#include <dwmapi.h>
#include "Settings.h"


///////////////////////////////////////////////////////////////////////////////


#define WNDCLASS_DRAG    APP_ID L".Drag"
#define LEAVE_MARGIN     24            // how far the mouse pulls a tab out


typedef struct {
   PVIEW  pv;                          // the document of the dragged tab
   double dGrabX;                      // where the mouse holds the tab: 0..1
   int    dyGrab;                      //   of its width; pixels from its top
   BOOL   fFloating;                   // alone in a window under the mouse
   BOOL   fSystemMove;                 // Windows is moving that window
   HWND   hwndTarget;                  //   until it reaches these tabs

   HWND            hwndFrom;           // Esc: where it was
   int             iFrom;
   WINDOWPLACEMENT wpFrom;
   RECT            rcFrom;
} TABDRAG;

static BOOL    s_fActive;
static TABDRAG s_td;


///////////////////////////////////////////////////////////////////////////////


static BOOL IsButtonDown(void) {

   return(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON :
      VK_LBUTTON) < 0);
}


static BOOL IsOverTabs(PFRAME pf, POINT pt, int nMargin) {

   RECT rc = { 0, 0, pf->cx, pf->cyStrip };
   InflateRect(&rc, nMargin, nMargin);
   ScreenToClient(pf->hwnd, &pt);
   return(PtInRect(&rc, pt));
}


// The frame whose tabs are visible at pt, under the window that is dragged
static PFRAME FindTarget(POINT pt, HWND hwndDragged) {

   int n = 0;                          // the order may change meanwhile
   for (HWND hwnd = GetTopWindow(NULL); hwnd != NULL && n < 2000;
      hwnd = GetWindow(hwnd, GW_HWNDNEXT), n++) {

      RECT rc;
      DWORD dwCloaked = 0;
      if (hwnd == hwndDragged || !IsWindowVisible(hwnd) || IsIconic(hwnd) ||
         (GetWindowExStyle(hwnd) & WS_EX_TRANSPARENT) ||
         !GetWindowRect(hwnd, &rc) || !PtInRect(&rc, pt))
         continue;
      if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &dwCloaked,
         sizeof(dwCloaked))) && dwCloaked != 0)
         continue;                     // on another virtual desktop
      if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS,
         &rc, sizeof(rc))) && !PtInRect(&rc, pt))
         continue;                     // on its invisible resizing border

      PFRAME pf = Frame_FromHwnd(hwnd);
      return((pf != NULL && pf->cTabs > 0 && IsWindowEnabled(hwnd) &&
         IsOverTabs(pf, pt, 0)) ? pf : NULL);
   }
   return(NULL);
}


///////////////////////////////////////////////////////////////////////////////


// Along the tabs of its frame
static void Slide(PFRAME pf, POINT pt) {

   int iTab;
   if (Frame_FromView(s_td.pv, &iTab) != pf)
      return;
   ScreenToClient(pf->hwnd, &pt);
   double x = pt.x - pf->xRow + pf->dScroll - s_td.dGrabX * pf->cxTab;
   x = chCLAMP(x, 0.0, (double) ((pf->cTabs - 1) * pf->cxTab));
   pf->pTabs[iTab].x = x;
   int iTo = (int) (x / pf->cxTab + 0.5);
   Frame_MoveTab(pf, iTab, iTo);
   TabStrip_Reveal(pf, iTo);
   TabStrip_Invalidate(pf);
}


// Puts the window so that the mouse holds its only tab where it did
static void MoveUnderMouse(PFRAME pf, POINT pt) {

   RECT rc;
   POINT ptClient = { 0, 0 };
   GetWindowRect(pf->hwnd, &rc);
   ClientToScreen(pf->hwnd, &ptClient);
   int x = ptClient.x - rc.left + pf->xRow + (int) (s_td.dGrabX * pf->cxTab);
   int y = ptClient.y - rc.top + pf->yTab + s_td.dyGrab;
   SetWindowPos(pf->hwnd, NULL, pt.x - x, pt.y - y, 0, 0,
      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}


// An empty hidden frame: one that the drag left behind, or a new one
static PFRAME GetEmptyFrame(void) {

   PFRAME pf = Frame_First();
   while (pf != NULL && pf->cTabs > 0)
      pf = pf->pNext;
   return((pf != NULL) ? pf : Frame_Create());
}


// No opening and closing effects: the window is already in the user's hand
static void SetTransitions(HWND hwnd, BOOL fOn) {

   BOOL fDisable = !fOn;
   DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &fDisable,
      sizeof(fDisable));
}


// Out of the tabs: alone in a window as large as the one it was in
static void Float(PFRAME pf, POINT pt) {

   int iTab;
   if (Frame_FromView(s_td.pv, &iTab) != pf)
      return;
   WINDOWPLACEMENT wp = { sizeof(wp) };
   RECT rc;
   GetWindowPlacement(pf->hwnd, &wp);
   GetWindowRect(pf->hwnd, &rc);
   if (IsZoomed(pf->hwnd))
      rc = wp.rcNormalPosition;        // only the size counts

   PFRAME pfNew = pf;
   if (pf->cTabs > 1) {
      pfNew = GetEmptyFrame();
      if (pfNew == NULL)
         return;
      pf->pvDragged = NULL;
      SetTransitions(pfNew->hwnd, FALSE);
      if (IsZoomed(pfNew->hwnd))
         ShowWindow(pfNew->hwnd, SW_HIDE);
      // First on the monitor of the mouse, so that it has the right DPI
      SetWindowPos(pfNew->hwnd, NULL, pt.x - (rc.right - rc.left) / 2, pt.y,
         rc.right - rc.left, rc.bottom - rc.top,
         SWP_NOZORDER | SWP_NOACTIVATE);
      Frame_DetachView(pf, iTab);
      Frame_AttachView(pfNew, s_td.pv, 0);
      TabStrip_Layout(pfNew, FALSE);
      Frame_Activate(pfNew, 0);
   } else if (IsZoomed(pf->hwnd)) {
      SetTransitions(pf->hwnd, FALSE);
      wp.showCmd = SW_SHOWNORMAL;
      SetWindowPlacement(pf->hwnd, &wp);
   }
   pfNew->pvDragged = NULL;
   TabStrip_Layout(pfNew, FALSE);
   MoveUnderMouse(pfNew, pt);
   ShowWindow(pfNew->hwnd, SW_SHOW);
   SetForegroundWindow(pfNew->hwnd);
   UpdateWindow(pfNew->hwnd);
   UpdateWindow(View_Hwnd(s_td.pv));
   s_td.fFloating = TRUE;
}


// Into the tabs of another window; the one it leaves is hidden until the end,
// unless another program opened a file in it meanwhile
static void Dock(PFRAME pfTo, POINT pt) {

   int iOld;
   PFRAME pfOld = Frame_FromView(s_td.pv, &iOld);
   if (pfOld == NULL || pfOld == pfTo)
      return;
   POINT ptClient = pt;
   ScreenToClient(pfTo->hwnd, &ptClient);
   double cx = pfTo->cxTab;
   int iTab = (int) ((ptClient.x - pfTo->xRow + pfTo->dScroll -
      s_td.dGrabX * cx) / cx + 0.5);
   iTab = chCLAMP(iTab, 0, pfTo->cTabs);

   Frame_DetachView(pfOld, iOld);
   pfTo->pvDragged = s_td.pv;
   Frame_AttachView(pfTo, s_td.pv, iTab);
   pfTo->pTabs[iTab].cx = pfTo->cxTab;    // it does not grow: it is here
   Frame_Activate(pfTo, iTab);
   SetForegroundWindow(pfTo->hwnd);
   if (pfOld->cTabs == 0) {
      SetTransitions(pfOld->hwnd, FALSE);
      ShowWindow(pfOld->hwnd, SW_HIDE);
   }
   s_td.fFloating = FALSE;
   Slide(pfTo, pt);
}


static void Move(POINT pt) {

   PFRAME pf = Frame_FromView(s_td.pv, NULL);
   if (!s_td.fFloating) {
      if (IsOverTabs(pf, pt, Frame_Dpi(pf, LEAVE_MARGIN)))
         Slide(pf, pt);
      else
         Float(pf, pt);
      return;
   }
   PFRAME pfTo = FindTarget(pt, pf->hwnd);
   if (pfTo != NULL)
      Dock(pfTo, pt);
   else
      MoveUnderMouse(pf, pt);
}


static void Cancel(void) {

   PFRAME pfFrom = Frame_FromHwnd(s_td.hwndFrom);
   int iTab;
   PFRAME pf = Frame_FromView(s_td.pv, &iTab);
   if (pfFrom == NULL)
      return;                          // gone: the tab stays where it is
   pf->pvDragged = NULL;
   if (pf != pfFrom) {
      Frame_DetachView(pf, iTab);
      Frame_AttachView(pfFrom, s_td.pv, s_td.iFrom);
      Frame_Activate(pfFrom, s_td.iFrom);
   } else {
      Frame_MoveTab(pf, iTab, s_td.iFrom);
   }
   if (pfFrom->cTabs == 1) {           // the window itself was moved
      SetWindowPlacement(pfFrom->hwnd, &s_td.wpFrom);
      if (!IsZoomed(pfFrom->hwnd))
         SetWindowPos(pfFrom->hwnd, NULL, s_td.rcFrom.left, s_td.rcFrom.top,
            s_td.rcFrom.right - s_td.rcFrom.left,
            s_td.rcFrom.bottom - s_td.rcFrom.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
   }
   SetForegroundWindow(pfFrom->hwnd);
   s_td.fFloating = FALSE;
}


///////////////////////////////////////////////////////////////////////////////


// Windows moves the floating window, until the button is released or (see
// TabDrag_OnMoving) it reaches the tabs of another one. FALSE: the drag is
// over.
static BOOL SystemMove(HWND hwndCapture) {

   POINT pt;
   PFRAME pf = Frame_FromView(s_td.pv, NULL);
   s_td.hwndTarget = NULL;
   s_td.fSystemMove = TRUE;
   ReleaseCapture();
   GetCursorPos(&pt);
   SendMessageW(pf->hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION,
      MAKELPARAM(pt.x, pt.y));
   s_td.fSystemMove = FALSE;

   if (Frame_FromView(s_td.pv, NULL) == NULL)
      return(FALSE);
   PFRAME pfTo = Frame_FromHwnd(s_td.hwndTarget);
   if (pfTo != NULL) {
      GetCursorPos(&pt);
      Dock(pfTo, pt);
      SetCapture(hwndCapture);
      return(IsButtonDown());
   }
   if (IsButtonDown())                 // Esc
      Cancel();
   return(FALSE);
}


void TabDrag_OnMoving(HWND hwnd) {

   if (!s_fActive || !s_td.fSystemMove || s_td.hwndTarget != NULL)
      return;
   POINT pt;
   GetCursorPos(&pt);
   PFRAME pfTo = FindTarget(pt, hwnd);
   if (pfTo != NULL) {
      s_td.hwndTarget = pfTo->hwnd;
      ReleaseCapture();                // ends the moving
   }
}


BOOL TabDrag_IsActive(void) {

   return(s_fActive);
}


// A hidden window at (0, 0) has the capture, because the window the drag
// starts from may disappear: its client coordinates are screen coordinates
static HWND CreateCaptureWindow(void) {

   static ATOM s_atom;
   if (s_atom == 0) {
      WNDCLASSEXW wc = { sizeof(wc) };
      wc.lpfnWndProc = DefWindowProcW;
      wc.hInstance = GetModuleHandleW(NULL);
      wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
      wc.lpszClassName = WNDCLASS_DRAG;
      s_atom = RegisterClassExW(&wc);
   }
   return(CreateWindowExW(WS_EX_TOOLWINDOW, WNDCLASS_DRAG, NULL, WS_POPUP,
      0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL));
}


void TabDrag_Run(PFRAME pf, int iTab, POINT ptDown, POINT ptNow) {

   if (s_fActive || iTab < 0 || iTab >= pf->cTabs)
      return;
   HWND hwndCapture = CreateCaptureWindow();
   if (hwndCapture == NULL)
      return;

   RECT rc;
   POINT pt = ptDown;
   ScreenToClient(pf->hwnd, &pt);
   TabStrip_TabRect(pf, iTab, &rc);
   ZeroMemory(&s_td, sizeof(s_td));
   s_td.pv = pf->pTabs[iTab].pv;
   s_td.dGrabX = (double) (pt.x - rc.left) / chMAX(1, rc.right - rc.left);
   s_td.dGrabX = chCLAMP(s_td.dGrabX, 0.0, 1.0);
   s_td.dyGrab = chCLAMP(pt.y - rc.top, 0, rc.bottom - rc.top - 1);
   s_td.hwndFrom = pf->hwnd;
   s_td.iFrom = iTab;
   s_td.wpFrom.length = sizeof(s_td.wpFrom);
   GetWindowPlacement(pf->hwnd, &s_td.wpFrom);
   GetWindowRect(pf->hwnd, &s_td.rcFrom);

   s_fActive = TRUE;
   SetCapture(hwndCapture);
   if (pf->cTabs == 1) {
      Float(pf, ptNow);
   } else {
      pf->pvDragged = s_td.pv;
      Move(ptNow);
   }

   // Every other message is still for the windows: painting, timers...
   MSG msg;
   for (BOOL fDone = FALSE; !fDone; ) {
      if (s_td.fFloating && IsButtonDown()) {
         fDone = !SystemMove(hwndCapture);
         continue;
      }
      if (!GetMessageW(&msg, NULL, 0, 0)) {
         PostQuitMessage((int) msg.wParam);
         break;
      }
      BOOL fMouse = (msg.hwnd == hwndCapture);
      pt.x = GET_X_LPARAM(msg.lParam);
      pt.y = GET_Y_LPARAM(msg.lParam);
      if (fMouse && msg.message == WM_MOUSEMOVE) {
         if (msg.wParam & MK_LBUTTON)
            Move(pt);
         else
            fDone = TRUE;              // released somewhere else
      } else if (fMouse && msg.message == WM_LBUTTONUP) {
         fDone = TRUE;
      } else if (msg.message == WM_KEYDOWN || msg.message == WM_KEYUP) {
         if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            Cancel();
            fDone = TRUE;
         }
      } else {
         TranslateMessage(&msg);
         DispatchMessageW(&msg);
      }
      if (Frame_FromView(s_td.pv, NULL) == NULL || GetCapture() != hwndCapture)
         fDone = TRUE;                 // the tab or the mouse was taken away
   }

   if (GetCapture() == hwndCapture)
      ReleaseCapture();
   DestroyWindow(hwndCapture);
   s_fActive = FALSE;

   // The tab glides to its place; windows without tabs go away
   for (PFRAME pfNext, pfEach = Frame_First(); pfEach != NULL;
      pfEach = pfNext) {
      pfNext = pfEach->pNext;
      if (pfEach->cTabs == 0) {
         DestroyWindow(pfEach->hwnd);
         continue;
      }
      SetTransitions(pfEach->hwnd, TRUE);
      if (pfEach->pvDragged != NULL) {
         pfEach->pvDragged = NULL;
         TabStrip_Layout(pfEach, TRUE);
      }
   }
}


//////////////////////////////// End of File //////////////////////////////////
