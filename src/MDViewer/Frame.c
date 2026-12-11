/******************************************************************************
Module:  Frame.c
Notices: MD Viewer
Purpose: The frame (see Frame.h): its window, its tabs and their commands.

         Ctrl+N, "+"                                 new tab
         Ctrl+Shift+N                                new window
         Ctrl+W, Ctrl+F4, middle click, "x"          close the tab
         Ctrl+Shift+T                                reopen a closed tab
         Ctrl+Tab, Ctrl+Page Down                    next tab
         Ctrl+Shift+Tab, Ctrl+Page Up                previous tab
         Ctrl+1 ... Ctrl+8, Ctrl+9                   that tab, the last one
         Ctrl+Shift+Page Up, Ctrl+Shift+Page Down    move the tab

         The two arrows on the left go back and forward in the active tab
         (the view has their keys).

         The windows and their tabs come back when the program starts again
         (Session.c).

         The client area covers the caption, so the tabs take the place of
         the title; the other three sides of the standard window frame stay,
         and with them its shadow, resizing and snapping.
******************************************************************************/


#include "FrameInt.h"
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <strsafe.h>
#include "About.h"
#include "DarkMode.h"
#include "Resource.h"
#include "Settings.h"


///////////////////////////////////////////////////////////////////////////////


#define WNDCLASS_FRAME   APP_ID L".Frame"

#define IDM_NEWTAB       401           // WM_COMMAND: keys and tab menu
#define IDM_NEWWINDOW    402
#define IDM_CLOSETAB     403           // the key: never closes the window
#define IDM_REOPEN       404
#define IDM_NEXTTAB      405
#define IDM_PREVTAB      406
#define IDM_MOVELEFT     407
#define IDM_MOVERIGHT    408
#define IDM_TAB1         411           // ... IDM_TAB1 + 7
#define IDM_LASTTAB      419

#define IDM_MENU_DUPLICATE    431      // only in the tab menu: they act on the
#define IDM_MENU_MOVEOUT      432      //   tab that was clicked
#define IDM_MENU_CLOSE        433
#define IDM_MENU_CLOSEOTHERS  434
#define IDM_MENU_CLOSERIGHT   435

static ACCEL s_aAccel[] = {
   { FVIRTKEY | FCONTROL,          'N',         IDM_NEWTAB },
   { FVIRTKEY | FCONTROL | FSHIFT, 'N',         IDM_NEWWINDOW },
   { FVIRTKEY | FCONTROL,          'W',         IDM_CLOSETAB },
   { FVIRTKEY | FCONTROL,          VK_F4,       IDM_CLOSETAB },
   { FVIRTKEY | FCONTROL | FSHIFT, 'T',         IDM_REOPEN },
   { FVIRTKEY | FCONTROL,          VK_TAB,      IDM_NEXTTAB },
   { FVIRTKEY | FCONTROL | FSHIFT, VK_TAB,      IDM_PREVTAB },
   { FVIRTKEY | FCONTROL,          VK_NEXT,     IDM_NEXTTAB },
   { FVIRTKEY | FCONTROL,          VK_PRIOR,    IDM_PREVTAB },
   { FVIRTKEY | FCONTROL | FSHIFT, VK_NEXT,     IDM_MOVERIGHT },
   { FVIRTKEY | FCONTROL | FSHIFT, VK_PRIOR,    IDM_MOVELEFT },
   { FVIRTKEY | FCONTROL,          '1',         IDM_TAB1 },
   { FVIRTKEY | FCONTROL,          '2',         IDM_TAB1 + 1 },
   { FVIRTKEY | FCONTROL,          '3',         IDM_TAB1 + 2 },
   { FVIRTKEY | FCONTROL,          '4',         IDM_TAB1 + 3 },
   { FVIRTKEY | FCONTROL,          '5',         IDM_TAB1 + 4 },
   { FVIRTKEY | FCONTROL,          '6',         IDM_TAB1 + 5 },
   { FVIRTKEY | FCONTROL,          '7',         IDM_TAB1 + 6 },
   { FVIRTKEY | FCONTROL,          '8',         IDM_TAB1 + 7 },
   { FVIRTKEY | FCONTROL,          '9',         IDM_LASTTAB }
};

static const VIEWPLACE s_vpWelcome = { L"", -1, 0 };


static HINSTANCE s_hinst;
static HACCEL    s_haccel;
static PFRAME    s_pfFirst;            // all the frames, the last used first
static int       s_nTheme;             // 0 follows Windows, 1 light, 2 dark
static BOOL      s_fDark;
static DWORD     s_dwMenuClosed;       // when the last system menu was closed

// Closed tabs, to reopen
#define MAX_CLOSED       25

typedef struct {
   VIEWPLACE vp;
   HWND      hwndFrame;
   int       iTab;
} CLOSEDTAB;

static CLOSEDTAB s_aClosed[MAX_CLOSED];
static int       s_cClosed;


static __inline PFRAME GetFrame(HWND hwnd) {

   return((PFRAME) GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}


///////////////////////////////////////////////////////////////////////////////
// The list of the frames


PFRAME Frame_First(void) {

   return(s_pfFirst);
}


BOOL Frame_Any(void) {

   return(s_pfFirst != NULL);
}


PFRAME Frame_FromHwnd(HWND hwnd) {

   PFRAME pf = s_pfFirst;
   while (pf != NULL && pf->hwnd != hwnd)
      pf = pf->pNext;
   return(pf);
}


PFRAME Frame_FromView(PVIEW pv, int* piTab) {

   for (PFRAME pf = s_pfFirst; pf != NULL; pf = pf->pNext) {
      for (int i = 0; i < pf->cTabs; i++) {
         if (pf->pTabs[i].pv == pv) {
            if (piTab != NULL)
               *piTab = i;
            return(pf);
         }
      }
   }
   return(NULL);
}


static void Frame_Unlink(PFRAME pf) {

   for (PFRAME* ppf = &s_pfFirst; *ppf != NULL; ppf = &(*ppf)->pNext) {
      if (*ppf == pf) {
         *ppf = pf->pNext;
         break;
      }
   }
}


static void Frame_LinkFirst(PFRAME pf) {

   Frame_Unlink(pf);
   pf->pNext = s_pfFirst;
   s_pfFirst = pf;
}


///////////////////////////////////////////////////////////////////////////////
// Theme


static BOOL SystemIsDark(void) {

   DWORD dw = 1, cb = sizeof(dw);
   RegGetValueW(HKEY_CURRENT_USER,
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
      L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &dw, &cb);
   return(dw == 0);
}


static void Frame_ApplyTheme(PFRAME pf) {

   DarkMode_SetWindow(pf->hwnd, s_fDark);      // border and system menu
   DarkMode_SetControl(pf->hwndTip, s_fDark);
   for (int i = 0; i < pf->cTabs; i++)
      View_ApplyTheme(pf->pTabs[i].pv, s_fDark);
   TabStrip_Invalidate(pf);
}


static void ApplyTheme(void) {

   s_fDark = (s_nTheme == 0) ? SystemIsDark() : (s_nTheme == 2);
   DarkMode_SetApp(s_fDark);                   // menus
   for (PFRAME pf = s_pfFirst; pf != NULL; pf = pf->pNext)
      Frame_ApplyTheme(pf);
}


BOOL Frame_IsDark(void) {

   return(s_fDark);
}


void Frame_ToggleTheme(void) {

   s_nTheme = s_fDark ? 1 : 2;
   Settings_SetDword(L"Theme", s_nTheme);
   ApplyTheme();
}


///////////////////////////////////////////////////////////////////////////////
// Tabs


static void Frame_ViewRect(PFRAME pf, RECT* prc) {

   SetRect(prc, 0, pf->cyStrip, pf->cx, chMAX(pf->cy, pf->cyStrip));
}


// The last n folders of a file's path
static void FolderTail(PCWSTR pszPath, int n, PWSTR psz, int cch) {

   WCHAR szDir[MAX_PATH];
   StringCchCopyW(szDir, chDIMOF(szDir), pszPath);
   PathRemoveFileSpecW(szDir);
   PCWSTR p = szDir + lstrlenW(szDir);
   for (int c = 0; n > 0 && p > szDir; p--) {
      if (p[-1] == L'\\' && *p != 0 && ++c == n)
         break;
   }
   StringCchCopyW(psz, cch, p);
}


// Names the tabs and the window (the taskbar shows its title). Files with the
// same name also show as much of their folders as it takes to tell them apart.
static void Frame_UpdateLabels(PFRAME pf) {

   for (int i = 0; i < pf->cTabs; i++) {
      PCWSTR pszPath = View_Path(pf->pTabs[i].pv);
      StringCchCopyW(pf->pTabs[i].szName, MAX_PATH,
         (pszPath[0] != 0) ? PathFindFileNameW(pszPath) : APP_NAME);
      pf->pTabs[i].szFolder[0] = 0;
   }
   for (int i = 0; i < pf->cTabs; i++) {
      PTAB pt = &pf->pTabs[i];
      PCWSTR pszPath = View_Path(pt->pv);
      for (int n = 1; pszPath[0] != 0 && n <= 4; n++) {
         BOOL fSame = FALSE;
         for (int k = 0; k < pf->cTabs && !fSame; k++) {
            PCWSTR pszOther = View_Path(pf->pTabs[k].pv);
            WCHAR sz[MAX_PATH];
            if (lstrcmpiW(pf->pTabs[k].szName, pt->szName) != 0 ||
               lstrcmpiW(pszOther, pszPath) == 0)
               continue;
            FolderTail(pszOther, n - 1, sz, chDIMOF(sz));
            fSame = (lstrcmpiW(sz, pt->szFolder) == 0);
         }
         if (!fSame)
            break;
         FolderTail(pszPath, n, pt->szFolder, MAX_PATH);
      }
   }

   if (pf->iActive >= 0) {
      WCHAR sz[MAX_PATH + 32];
      PCWSTR pszPath = View_Path(pf->pTabs[pf->iActive].pv);
      if (pszPath[0] == 0)
         StringCchCopyW(sz, chDIMOF(sz), APP_NAME);
      else
         StringCchPrintfW(sz, chDIMOF(sz), L"%s - " APP_NAME,
            PathFindFileNameW(pszPath));
      SetWindowTextW(pf->hwnd, sz);
   }
   TabStrip_Invalidate(pf);
   Session_Changed();
}


void Frame_OnViewChanged(PVIEW pv) {

   PFRAME pf = Frame_FromView(pv, NULL);
   if (pf != NULL)
      Frame_UpdateLabels(pf);
}


static void Frame_ForgetMouse(PFRAME pf) {

   pf->nHot = pf->nPressed = PART_NONE;
   pf->iHot = pf->iPressed = pf->iMiddle = -1;
}


BOOL Frame_AttachView(PFRAME pf, PVIEW pv, int iTab) {

   if (pf->cTabs == pf->cTabsMax) {
      int cMax = pf->cTabsMax + 16;
      PTAB p = (PTAB) ((pf->pTabs == NULL) ?
         HeapAlloc(GetProcessHeap(), 0, cMax * sizeof(TAB)) :
         HeapReAlloc(GetProcessHeap(), 0, pf->pTabs, cMax * sizeof(TAB)));
      if (p == NULL)
         return(FALSE);
      pf->pTabs = p;
      pf->cTabsMax = cMax;
   }
   if (GetParent(View_Hwnd(pv)) != pf->hwnd)
      SetParent(View_Hwnd(pv), pf->hwnd);
   View_SetDpi(pv, pf->nDpi);

   iTab = chCLAMP(iTab, 0, pf->cTabs);
   MoveMemory(&pf->pTabs[iTab + 1], &pf->pTabs[iTab],
      (pf->cTabs - iTab) * sizeof(TAB));
   pf->cTabs++;
   if (iTab <= pf->iActive)
      pf->iActive++;
   PTAB pt = &pf->pTabs[iTab];
   ZeroMemory(pt, sizeof(*pt));
   pt->pv = pv;
   pt->x = iTab * pf->cxTab;           // opens from nothing in its place
   pf->cxFrozen = 0;
   Frame_ForgetMouse(pf);
   Frame_UpdateLabels(pf);
   TabStrip_Layout(pf, TRUE);
   return(TRUE);
}


void Frame_DetachView(PFRAME pf, int iTab) {

   pf->cTabs--;
   MoveMemory(&pf->pTabs[iTab], &pf->pTabs[iTab + 1],
      (pf->cTabs - iTab) * sizeof(TAB));
   Frame_ForgetMouse(pf);
   if (iTab < pf->iActive) {
      pf->iActive--;
   } else if (iTab == pf->iActive) {
      pf->iActive = -1;
      if (pf->cTabs > 0)
         Frame_Activate(pf, chMIN(iTab, pf->cTabs - 1));
   }
   Frame_UpdateLabels(pf);
   TabStrip_Layout(pf, TRUE);
}


void Frame_MoveTab(PFRAME pf, int iFrom, int iTo) {

   iTo = chCLAMP(iTo, 0, pf->cTabs - 1);
   if (iFrom == iTo)
      return;
   TAB tab = pf->pTabs[iFrom];
   PVIEW pvActive = pf->pTabs[pf->iActive].pv;
   if (iFrom < iTo)
      MoveMemory(&pf->pTabs[iFrom], &pf->pTabs[iFrom + 1],
         (iTo - iFrom) * sizeof(TAB));
   else
      MoveMemory(&pf->pTabs[iTo + 1], &pf->pTabs[iTo],
         (iFrom - iTo) * sizeof(TAB));
   pf->pTabs[iTo] = tab;
   Frame_FromView(pvActive, &pf->iActive);
   TabStrip_Layout(pf, TRUE);
   Session_Changed();
}


void Frame_Activate(PFRAME pf, int iTab) {

   if (iTab < 0 || iTab >= pf->cTabs)
      return;
   PVIEW pvOld = (pf->iActive >= 0) ? pf->pTabs[pf->iActive].pv : NULL;
   PVIEW pv = pf->pTabs[iTab].pv;
   if (pv == pvOld)
      return;
   pf->iActive = iTab;
   pf->cOpened = 0;
   Frame_UpdateLabels(pf);
   TabStrip_Reveal(pf, iTab);
   UpdateWindow(pf->hwnd);             // before a file that takes its time

   RECT rc;
   Frame_ViewRect(pf, &rc);
   View_Show(pv, &rc);
   if (pvOld != NULL)
      View_Hide(pvOld);
   if (GetActiveWindow() == pf->hwnd)
      View_SetFocus(pv);
}


// A new tab, shown or behind the others; its position, or -1
static int Frame_NewTab(PFRAME pf, const VIEWPLACE* pvp, PCWSTR pszFragment,
   int iTab, BOOL fActivate) {

   PVIEW pv = View_Create(pf->hwnd, pvp, pszFragment);
   if (pv == NULL)
      return(-1);
   iTab = chCLAMP(iTab, 0, pf->cTabs);
   if (!Frame_AttachView(pf, pv, iTab)) {
      View_Destroy(pv);
      return(-1);
   }
   if (fActivate)
      Frame_Activate(pf, iTab);
   return(iTab);
}


static void Closed_Push(PFRAME pf, int iTab) {

   CLOSEDTAB ct;
   View_GetPlace(pf->pTabs[iTab].pv, &ct.vp);
   ct.hwndFrame = pf->hwnd;
   ct.iTab = iTab;
   if (ct.vp.szPath[0] == 0)
      return;                          // a welcome page is no loss
   if (s_cClosed == MAX_CLOSED)
      MoveMemory(s_aClosed, s_aClosed + 1, --s_cClosed * sizeof(CLOSEDTAB));
   s_aClosed[s_cClosed++] = ct;
}


// Ctrl+Shift+T: in the window it was in, or else in this one
static void Frame_ReopenTab(PFRAME pf) {

   if (s_cClosed == 0)
      return;
   CLOSEDTAB ct = s_aClosed[--s_cClosed];
   PFRAME pfWas = Frame_FromHwnd(ct.hwndFrame);
   if (pfWas != NULL && pfWas->cTabs > 0 && IsWindowEnabled(pfWas->hwnd)) {
      Frame_NewTab(pfWas, &ct.vp, NULL, ct.iTab, TRUE);
      if (pfWas != pf)
         Frame_ToFront(pfWas);
   } else {
      Frame_NewTab(pf, &ct.vp, NULL, pf->cTabs, TRUE);
   }
}


// fMouse: the next "x" comes under the mouse, so the tabs keep their width
// until it leaves them
static void Frame_CloseTab(PFRAME pf, int iTab, BOOL fMouse) {

   if (iTab < 0 || iTab >= pf->cTabs)
      return;
   if (pf->cTabs == 1) {               // the window goes with its last tab
      PostMessageW(pf->hwnd, WM_CLOSE, 0, 0);
      return;
   }
   if (!fMouse)
      pf->cxFrozen = 0;
   else if (iTab < pf->cTabs - 1)
      pf->cxFrozen = pf->cxTab;
   else
      pf->cxFrozen = chMIN(Frame_Dpi(pf, TAB_MAX),
         pf->cxTab * pf->cTabs / (pf->cTabs - 1));
   Closed_Push(pf, iTab);
   PVIEW pv = pf->pTabs[iTab].pv;
   Frame_DetachView(pf, iTab);
   View_Destroy(pv);
}


// Ctrl+W: only Alt+F4 closes a window from the keyboard, so the last tab
// goes back to the welcome page
static void Frame_CloseTabKey(PFRAME pf) {

   if (pf->cTabs > 1) {
      Frame_CloseTab(pf, pf->iActive, FALSE);
   } else if (View_Path(pf->pTabs[0].pv)[0] != 0) {
      Closed_Push(pf, 0);
      View_Open(pf->pTabs[0].pv, L"", NULL, TRUE);
   }
}


///////////////////////////////////////////////////////////////////////////////
// Windows


// Cascaded over the windows already there
int Frame_PlaceWindow(PFRAME pf, PFRAME pfLike) {

   WINDOWPLACEMENT wp = { sizeof(wp) };
   DWORD cb = sizeof(wp);
   BOOL fKnown;
   if (pfLike != NULL)
      fKnown = GetWindowPlacement(pfLike->hwnd, &wp);
   else
      fKnown = (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Placement",
         RRF_RT_REG_BINARY, NULL, &wp, &cb) == ERROR_SUCCESS) &&
         cb == sizeof(wp) && wp.length == sizeof(wp);

   if (!fKnown) {
      MONITORINFO mi = { sizeof(mi) };
      POINT pt;
      GetCursorPos(&pt);
      GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
      int cxWork = mi.rcWork.right - mi.rcWork.left;
      int cyWork = mi.rcWork.bottom - mi.rcWork.top;
      int cx = chMIN(Frame_Dpi(pf, 960), cxWork - Frame_Dpi(pf, 40));
      int cy = chMIN(Frame_Dpi(pf, 1100), cyWork - Frame_Dpi(pf, 32));
      SetWindowPos(pf->hwnd, NULL, mi.rcWork.left + (cxWork - cx) / 2,
         mi.rcWork.top + (cyWork - cy) / 2, cx, cy,
         SWP_NOZORDER | SWP_NOACTIVATE);
      wp.length = sizeof(wp);
      GetWindowPlacement(pf->hwnd, &wp);
      wp.showCmd = SW_SHOWNORMAL;
   }

   for (int n = 0; n < 16; n++) {
      BOOL fClash = FALSE;
      HWND hwndOther = NULL;
      while (!fClash && (hwndOther = FindWindowExW(NULL, hwndOther,
         WNDCLASS_FRAME, NULL)) != NULL) {
         WINDOWPLACEMENT wpo = { sizeof(wpo) };
         if (hwndOther != pf->hwnd && GetWindowPlacement(hwndOther, &wpo) &&
            abs(wpo.rcNormalPosition.left - wp.rcNormalPosition.left) < 4 &&
            abs(wpo.rcNormalPosition.top - wp.rcNormalPosition.top) < 4)
            fClash = TRUE;
      }
      if (!fClash)
         break;
      OffsetRect(&wp.rcNormalPosition, Frame_Dpi(pf, 28), Frame_Dpi(pf, 28));
   }

   int nShow = (wp.showCmd == SW_SHOWMAXIMIZED) ? SW_SHOWMAXIMIZED :
      SW_SHOWNORMAL;
   wp.showCmd = SW_HIDE;
   wp.flags = 0;
   SetWindowPlacement(pf->hwnd, &wp);
   return(nShow);
}


PFRAME Frame_Create(void) {

   PFRAME pf = (PFRAME) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
      sizeof(FRAME));
   if (pf == NULL)
      return(NULL);
   pf->iActive = -1;
   Frame_ForgetMouse(pf);
   PFRAME pfCreate = pf;
   HWND hwnd = CreateWindowExW(0, WNDCLASS_FRAME, APP_NAME,
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
      CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, s_hinst, &pfCreate);
   if (pfCreate != NULL)
      HeapFree(GetProcessHeap(), 0, pfCreate);
   return((hwnd != NULL) ? pf : NULL);
}


static PFRAME Frame_NewWindow(const VIEWPLACE* pvp, PCWSTR pszFragment,
   PFRAME pfLike) {

   PFRAME pf = Frame_Create();
   if (pf == NULL)
      return(NULL);
   int nShow = Frame_PlaceWindow(pf, pfLike);
   if (Frame_NewTab(pf, pvp, pszFragment, 0, FALSE) < 0) {
      DestroyWindow(pf->hwnd);
      return(NULL);
   }
   if (View_IsSlow(pf->pTabs[0].pv)) { // the window shows up before the file
      ShowWindow(pf->hwnd, nShow);
      UpdateWindow(pf->hwnd);
   }
   Frame_Activate(pf, 0);
   ShowWindow(pf->hwnd, nShow);
   SetForegroundWindow(pf->hwnd);
   UpdateWindow(pf->hwnd);
   return(pf);
}


// The tab menu's "Move to New Window"
static void Frame_MoveOut(PFRAME pf, int iTab) {

   if (pf->cTabs < 2)
      return;
   PFRAME pfNew = Frame_Create();
   if (pfNew == NULL)
      return;
   int nShow = Frame_PlaceWindow(pfNew, pf);
   PVIEW pv = pf->pTabs[iTab].pv;
   Frame_DetachView(pf, iTab);
   Frame_AttachView(pfNew, pv, 0);
   Frame_Activate(pfNew, 0);
   ShowWindow(pfNew->hwnd, nShow);
   SetForegroundWindow(pfNew->hwnd);
}


void Frame_ToFront(PFRAME pf) {

   if (IsIconic(pf->hwnd))
      ShowWindow(pf->hwnd, SW_RESTORE);
   SetForegroundWindow(IsWindowEnabled(pf->hwnd) ? pf->hwnd :
      GetLastActivePopup(pf->hwnd));
}


static BOOL IsOnThisDesktop(HWND hwnd) {

   BOOL fHere = TRUE;
   IVirtualDesktopManager* pvdm;
   if (SUCCEEDED(CoCreateInstance(&CLSID_VirtualDesktopManager, NULL,
      CLSCTX_INPROC_SERVER, &IID_IVirtualDesktopManager, (PVOID*) &pvdm))) {
      if (FAILED(IVirtualDesktopManager_IsWindowOnCurrentVirtualDesktop(pvdm,
         hwnd, &fHere)))
         fHere = TRUE;
      IVirtualDesktopManager_Release(pvdm);
   }
   return(fHere);
}


///////////////////////////////////////////////////////////////////////////////
// Opening files


static void MakePlace(PVIEWPLACE pvp, PCWSTR pszPath) {

   *pvp = s_vpWelcome;
   if (pszPath[0] != 0 && GetFullPathNameW(pszPath, chDIMOF(pvp->szPath),
      pvp->szPath, NULL) == 0)
      StringCchCopyW(pvp->szPath, chDIMOF(pvp->szPath), pszPath);
}


static void Frame_OpenFile(PCWSTR pszPath) {

   // Already open: that tab
   for (PFRAME pf = s_pfFirst; pf != NULL; pf = pf->pNext) {
      for (int i = 0; i < pf->cTabs; i++) {
         if (lstrcmpiW(View_Path(pf->pTabs[i].pv), pszPath) == 0 &&
            IsOnThisDesktop(pf->hwnd)) {
            Frame_ToFront(pf);
            Frame_Activate(pf, i);
            return;
         }
      }
   }

   PFRAME pf = s_pfFirst;
   while (pf != NULL && (pf->cTabs == 0 || !IsWindowEnabled(pf->hwnd) ||
      !IsOnThisDesktop(pf->hwnd)))
      pf = pf->pNext;
   VIEWPLACE vp;
   MakePlace(&vp, pszPath);
   if (pf == NULL) {
      Frame_NewWindow(&vp, NULL, s_pfFirst);
      return;
   }
   Frame_ToFront(pf);
   PVIEW pvActive = pf->pTabs[pf->iActive].pv;
   if (View_Path(pvActive)[0] == 0)    // takes the place of a welcome page
      View_Open(pvActive, vp.szPath, NULL, TRUE);
   else
      Frame_NewTab(pf, &vp, NULL, pf->cTabs, TRUE);
}


void Frame_Start(PCWSTR pszzFiles, BOOL fSession) {

   if (fSession)
      Session_Restore();
   if (*pszzFiles != 0 || s_pfFirst == NULL)
      Frame_OpenFiles(pszzFiles);
}


void Frame_OpenFiles(PCWSTR pszzFiles) {

   if (*pszzFiles == 0)
      Frame_NewWindow(&s_vpWelcome, NULL, s_pfFirst);
   for (PCWSTR psz = pszzFiles; *psz != 0; psz += lstrlenW(psz) + 1)
      Frame_OpenFile(psz);
}


// Behind the active tab, after the ones already opened from it
void Frame_OpenTab(PVIEW pvFrom, PCWSTR pszPath, PCWSTR pszFragment) {

   int iFrom;
   VIEWPLACE vp;
   PFRAME pf = Frame_FromView(pvFrom, &iFrom);
   if (pf == NULL)
      return;
   MakePlace(&vp, pszPath);
   if (Frame_NewTab(pf, &vp, pszFragment, iFrom + 1 + pf->cOpened, FALSE) >= 0)
      pf->cOpened++;
}


void Frame_OpenWindow(PVIEW pvFrom, PCWSTR pszPath, PCWSTR pszFragment) {

   VIEWPLACE vp;
   MakePlace(&vp, pszPath);
   Frame_NewWindow(&vp, pszFragment, Frame_FromView(pvFrom, NULL));
}


///////////////////////////////////////////////////////////////////////////////
// Window messages


static BOOL Frame_OnCreate(HWND hwnd, LPCREATESTRUCT pcs) {

   UNREFERENCED_PARAMETER(pcs);
   PFRAME pf = GetFrame(hwnd);
   pf->nDpi = GetDpiForWindow(hwnd);
   TabStrip_CreateFonts(pf);

   pf->hwndTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
      WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, hwnd, NULL, s_hinst,
      NULL);
   TOOLINFOW ti = { sizeof(ti) };
   ti.uFlags = TTF_SUBCLASS;
   ti.hwnd = hwnd;
   ti.uId = 1;
   ti.lpszText = LPSTR_TEXTCALLBACKW;  // the path of the tab under the mouse
   SendMessageW(pf->hwndTip, TTM_ADDTOOLW, 0, (LPARAM) &ti);

   HMENU hmenuSys = GetSystemMenu(hwnd, FALSE);
   AppendMenuW(hmenuSys, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenuSys, MF_STRING, IDM_ABOUT, About_MenuText());

   DragAcceptFiles(hwnd, TRUE);
   Frame_LinkFirst(pf);
   Frame_ApplyTheme(pf);
   // The frame without its caption (see Frame_OnNcCalcSize)
   SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE |
      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
   return(TRUE);
}


static void Frame_OnDestroy(HWND hwnd) {

   PFRAME pf = GetFrame(hwnd);
   KillTimer(hwnd, TIMER_STRIP);
   Session_OnClose(pf);
   if (pf->cTabs > 0) {                // not one that a drag left empty
      WINDOWPLACEMENT wp = { sizeof(wp) };
      if (GetWindowPlacement(hwnd, &wp))
         RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Placement",
            REG_BINARY, &wp, sizeof(wp));
   }
   for (int i = 0; i < pf->cTabs; i++)
      Closed_Push(pf, i);
   Frame_Unlink(pf);
   pf->cTabs = 0;                      // Windows destroys the views next
   pf->iActive = -1;
   TabStrip_FreeFonts(pf);
}


static void Frame_OnNcDestroy(HWND hwnd) {

   PFRAME pf = GetFrame(hwnd);
   SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
   if (pf->pTabs != NULL)
      HeapFree(GetProcessHeap(), 0, pf->pTabs);
   HeapFree(GetProcessHeap(), 0, pf);  // the program ends without frames
}


static BOOL HasAutoHideBar(UINT uEdge, const RECT* prcMonitor) {

   APPBARDATA abd = { sizeof(abd) };
   abd.uEdge = uEdge;
   abd.rc = *prcMonitor;
   return(SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &abd) != 0);
}


// The client area takes the caption too. A maximized window is larger than
// the screen by its resizing borders, and leaves a line free for a taskbar
// that hides itself, or the mouse could not call it.
static LRESULT Frame_OnNcCalcSize(HWND hwnd, WPARAM wParam, LPARAM lParam) {

   RECT* prc = (RECT*) lParam;         // also the first of NCCALCSIZE_PARAMS
   int yTop = prc->top;
   LRESULT lResult = DefWindowProcW(hwnd, WM_NCCALCSIZE, wParam, lParam);
   if (lResult != 0)
      return(lResult);
   prc->top = yTop;
   if (IsZoomed(hwnd)) {
      UINT nDpi = GetDpiForWindow(hwnd);
      prc->top += GetSystemMetricsForDpi(SM_CYSIZEFRAME, nDpi) +
         GetSystemMetricsForDpi(SM_CXPADDEDBORDER, nDpi);
      MONITORINFO mi = { sizeof(mi) };
      GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
      APPBARDATA abd = { sizeof(abd) };
      if (SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) {
         if (HasAutoHideBar(ABE_BOTTOM, &mi.rcMonitor))     prc->bottom -= 2;
         else if (HasAutoHideBar(ABE_TOP, &mi.rcMonitor))   prc->top += 2;
         else if (HasAutoHideBar(ABE_LEFT, &mi.rcMonitor))  prc->left += 2;
         else if (HasAutoHideBar(ABE_RIGHT, &mi.rcMonitor)) prc->right -= 2;
      }
   }
   return(0);
}


static UINT Frame_OnNcHitTest(HWND hwnd, int x, int y) {

   PFRAME pf = GetFrame(hwnd);
   UINT uHit = FORWARD_WM_NCHITTEST(hwnd, x, y, DefWindowProcW);
   if (uHit != HTCLIENT)
      return(uHit);                    // the borders on three sides
   POINT pt = { x, y };
   ScreenToClient(hwnd, &pt);
   if (!IsZoomed(hwnd) && pt.y < Frame_Dpi(pf, 5)) {
      int cxCorner = Frame_Dpi(pf, 12);
      return((pt.x < cxCorner) ? HTTOPLEFT :
         (pt.x >= pf->cx - cxCorner) ? HTTOPRIGHT : HTTOP);
   }
   int iTab;
   switch (TabStrip_HitTest(pf, pt.x, pt.y, &iTab)) {
   case PART_CAPTION: return(HTCAPTION);
   case PART_ICON:    return(HTSYSMENU);
   case PART_MIN:     return(HTMINBUTTON);
   case PART_MAX:     return(HTMAXBUTTON);     // Windows 11: snap layouts
   case PART_CLOSE:   return(HTCLOSE);
   }
   return(HTCLIENT);
}


static int PartFromHit(UINT uHit) {

   return((uHit == HTMINBUTTON) ? PART_MIN : (uHit == HTMAXBUTTON) ? PART_MAX :
      (uHit == HTCLOSE) ? PART_CLOSE : PART_NONE);
}


// The parts that are ours, in the client area
static BOOL IsClientPart(int nPart) {

   return(nPart == PART_TAB || nPart == PART_TABCLOSE || nPart == PART_NEW ||
      nPart == PART_BACK || nPart == PART_FORWARD);
}


static PCWSTR Frame_TipText(PFRAME pf) {

   BOOL fIt = IsItalian();
   switch (pf->nHot) {
   case PART_BACK:
      return(fIt ? L"Indietro (Alt+\x2190)" : L"Back (Alt+\x2190)");
   case PART_FORWARD:
      return(fIt ? L"Avanti (Alt+\x2192)" : L"Forward (Alt+\x2192)");
   case PART_NEW:
      return(fIt ? L"Nuova scheda (Ctrl+N)" : L"New tab (Ctrl+N)");
   }
   return((pf->iHot >= 0 && pf->iHot < pf->cTabs) ?
      View_Path(pf->pTabs[pf->iHot].pv) : L"");
}


static void Frame_SetHot(PFRAME pf, int nPart, int iTab) {

   if (nPart != PART_TAB && nPart != PART_TABCLOSE)
      iTab = -1;
   if (nPart == pf->nHot && iTab == pf->iHot)
      return;
   BOOL fSameTip = (iTab >= 0 && iTab == pf->iHot);
   pf->nHot = nPart;
   pf->iHot = iTab;
   TabStrip_Invalidate(pf);

   if (!fSameTip) {
      TOOLINFOW ti = { sizeof(ti) };
      ti.hwnd = pf->hwnd;
      ti.uId = 1;
      if (iTab >= 0)
         TabStrip_TabRect(pf, iTab, &ti.rect);
      else if (IsClientPart(nPart))
         TabStrip_PartRect(pf, nPart, &ti.rect);
      SendMessageW(pf->hwndTip, TTM_NEWTOOLRECTW, 0, (LPARAM) &ti);
      SendMessageW(pf->hwndTip, TTM_POP, 0, 0);
   }
}


static void Frame_TrackLeave(PFRAME pf, BOOL fNonClient) {

   BOOL* pfTrack = fNonClient ? &pf->fTrackNcLeave : &pf->fTrackLeave;
   if (!*pfTrack) {
      TRACKMOUSEEVENT tme = { sizeof(tme),
         TME_LEAVE | (fNonClient ? TME_NONCLIENT : 0), pf->hwnd, 0 };
      *pfTrack = TrackMouseEvent(&tme);
   }
}


// The mouse left the client area, or the rest: from one to the other the
// news of where it is now may come first. Out of the strip, the tabs may take
// their width again.
static void Frame_OnLeave(PFRAME pf, BOOL fNonClient) {

   BOOL fHotNc = (pf->nHot == PART_MIN || pf->nHot == PART_MAX ||
      pf->nHot == PART_CLOSE);
   if (fHotNc == fNonClient)
      Frame_SetHot(pf, PART_NONE, -1);

   POINT pt;
   GetCursorPos(&pt);
   BOOL fOver = (WindowFromPoint(pt) == pf->hwnd);
   if (fOver && !fNonClient &&
      Frame_OnNcHitTest(pf->hwnd, pt.x, pt.y) == HTCLIENT)
      Frame_TrackLeave(pf, FALSE);     // it did not go: a tooltip, a capture
   ScreenToClient(pf->hwnd, &pt);
   if (pf->cxFrozen != 0 && (!fOver || pt.y >= pf->cyStrip)) {
      pf->cxFrozen = 0;
      TabStrip_Layout(pf, TRUE);
   }
}


// The tabs slide under a mouse that stays still
static void Frame_UpdateHot(PFRAME pf) {

   if (!pf->fTrackLeave || pf->nPressed != PART_NONE)
      return;
   POINT pt;
   int iTab;
   GetCursorPos(&pt);
   ScreenToClient(pf->hwnd, &pt);
   int nPart = TabStrip_HitTest(pf, pt.x, pt.y, &iTab);
   if (IsClientPart(nPart))
      Frame_SetHot(pf, nPart, iTab);
   else
      Frame_SetHot(pf, PART_NONE, -1);
}


static void Frame_OnMouseMove(HWND hwnd, int x, int y, UINT keyFlags) {

   UNREFERENCED_PARAMETER(keyFlags);
   PFRAME pf = GetFrame(hwnd);
   Frame_TrackLeave(pf, FALSE);

   if (pf->nPressed == PART_TAB && GetCapture() == hwnd) {
      if (abs(x - pf->ptDown.x) > GetSystemMetrics(SM_CXDRAG) ||
         abs(y - pf->ptDown.y) > GetSystemMetrics(SM_CYDRAG)) {
         POINT ptDown = pf->ptDown, ptNow = { x, y };
         int iTab = pf->iPressed;
         ClientToScreen(hwnd, &ptDown);
         ClientToScreen(hwnd, &ptNow);
         Frame_ForgetMouse(pf);
         TabDrag_Run(pf, iTab, ptDown, ptNow);
      }
      return;                          // pf may be gone
   }
   int iTab;
   int nPart = TabStrip_HitTest(pf, x, y, &iTab);
   if (pf->nPressed != PART_NONE && (nPart != pf->nPressed ||
      iTab != pf->iPressed))
      nPart = PART_NONE;               // pressed, but the mouse went away
   Frame_SetHot(pf, nPart, iTab);
}


static void Frame_OnLButtonDown(HWND hwnd, BOOL fDoubleClick, int x, int y,
   UINT keyFlags) {

   UNREFERENCED_PARAMETER(fDoubleClick);
   UNREFERENCED_PARAMETER(keyFlags);
   PFRAME pf = GetFrame(hwnd);
   int iTab;
   int nPart = TabStrip_HitTest(pf, x, y, &iTab);
   if (!IsClientPart(nPart))
      return;
   SetCapture(hwnd);
   pf->nPressed = nPart;
   pf->iPressed = iTab;
   pf->ptDown.x = x;
   pf->ptDown.y = y;
   Frame_SetHot(pf, nPart, iTab);
   TabStrip_Invalidate(pf);
   if (nPart == PART_TAB)
      Frame_Activate(pf, iTab);
}


static void Frame_OnLButtonUp(HWND hwnd, int x, int y, UINT keyFlags) {

   UNREFERENCED_PARAMETER(keyFlags);
   PFRAME pf = GetFrame(hwnd);
   int nPressed = pf->nPressed, iPressed = pf->iPressed, iTab;
   int nPart = TabStrip_HitTest(pf, x, y, &iTab);
   if (GetCapture() == hwnd)
      ReleaseCapture();                // forgets what was pressed
   if (nPart != nPressed || iTab != iPressed)
      return;
   if (nPart == PART_NEW)
      Frame_NewTab(pf, &s_vpWelcome, NULL, pf->cTabs, TRUE);
   else if (nPart == PART_TABCLOSE)
      Frame_CloseTab(pf, iTab, TRUE);
   else if ((nPart == PART_BACK || nPart == PART_FORWARD) && pf->iActive >= 0)
      View_GoHistory(pf->pTabs[pf->iActive].pv, nPart == PART_BACK);
}


static void Frame_OnMButton(PFRAME pf, int x, int y, BOOL fDown) {

   int iTab, iMiddle = pf->iMiddle;
   TabStrip_HitTest(pf, x, y, &iTab);
   pf->iMiddle = fDown ? iTab : -1;
   if (!fDown && iTab >= 0 && iTab == iMiddle)
      Frame_CloseTab(pf, iTab, TRUE);
}


// Minimize, maximize and close: the default processing would draw the old
// buttons over the tabs
static BOOL Frame_OnNcMouse(PFRAME pf, UINT uMsg, UINT uHit) {

   int nPart = PartFromHit(uHit);
   switch (uMsg) {
   case WM_NCMOUSEMOVE:
      Frame_TrackLeave(pf, TRUE);
      if (pf->nPressed != PART_NONE && nPart != pf->nPressed) {
         pf->nPressed = PART_NONE;
         TabStrip_Invalidate(pf);
      }
      Frame_SetHot(pf, nPart, -1);
      break;

   case WM_NCLBUTTONDOWN:
   case WM_NCLBUTTONDBLCLK:
      pf->nPressed = nPart;
      pf->iPressed = -1;
      Frame_SetHot(pf, nPart, -1);
      TabStrip_Invalidate(pf);
      break;

   case WM_NCLBUTTONUP:
      if (nPart != PART_NONE && nPart == pf->nPressed) {
         Frame_SetHot(pf, PART_NONE, -1);
         PostMessageW(pf->hwnd, WM_SYSCOMMAND, (nPart == PART_MIN) ?
            SC_MINIMIZE : (nPart == PART_CLOSE) ? SC_CLOSE :
            IsZoomed(pf->hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
      }
      pf->nPressed = PART_NONE;
      break;
   }
   return(nPart != PART_NONE);
}


// DefWindowProc shows the system menu only for the keyboard, when there is no
// caption
static void Frame_OnSystemMenu(PFRAME pf, int x, int y) {

   HWND hwnd = pf->hwnd;
   BOOL fZoomed = IsZoomed(hwnd);
   HMENU hmenu = GetSystemMenu(hwnd, FALSE);
   EnableMenuItem(hmenu, SC_RESTORE, fZoomed ? MF_ENABLED : MF_GRAYED);
   EnableMenuItem(hmenu, SC_MOVE, fZoomed ? MF_GRAYED : MF_ENABLED);
   EnableMenuItem(hmenu, SC_SIZE, fZoomed ? MF_GRAYED : MF_ENABLED);
   EnableMenuItem(hmenu, SC_MINIMIZE, MF_ENABLED);
   EnableMenuItem(hmenu, SC_MAXIMIZE, fZoomed ? MF_GRAYED : MF_ENABLED);
   SetMenuDefaultItem(hmenu, SC_CLOSE, FALSE);

   UINT uAlign = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN :
      TPM_LEFTALIGN;
   int nCmd = TrackPopupMenuEx(hmenu, uAlign | TPM_TOPALIGN | TPM_RETURNCMD, x,
      y, hwnd, NULL);
   s_dwMenuClosed = GetTickCount();
   if (nCmd != 0)
      PostMessageW(hwnd, WM_SYSCOMMAND, nCmd, 0);
}


// The icon: a click opens the system menu and closes it, two close the window
static void Frame_OnIcon(PFRAME pf, UINT uMsg) {

   if (uMsg == WM_NCLBUTTONDBLCLK) {
      PostMessageW(pf->hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
   } else if (GetTickCount() - s_dwMenuClosed > 100) {
      POINT pt = { pf->xIcon, pf->cyStrip };
      ClientToScreen(pf->hwnd, &pt);
      Frame_OnSystemMenu(pf, pt.x, pt.y);
   }
}


static void Frame_OnMouseWheel(HWND hwnd, int xPos, int yPos, int zDelta,
   UINT fwKeys) {

   PFRAME pf = GetFrame(hwnd);
   POINT pt = { xPos, yPos };
   ScreenToClient(hwnd, &pt);
   if (pt.y < pf->cyStrip && pf->nScrollMax > 0)
      TabStrip_ScrollBy(pf, -MulDiv(zDelta, pf->cxTab, WHEEL_DELTA));
   else if (pf->iActive >= 0)
      FORWARD_WM_MOUSEWHEEL(View_Hwnd(pf->pTabs[pf->iActive].pv), xPos, yPos,
         zDelta, fwKeys, SendMessageW);
}


static void Frame_OnSize(HWND hwnd, UINT state, int cx, int cy) {

   PFRAME pf = GetFrame(hwnd);
   Session_Changed();                  // maximized, restored, minimized
   if (state == SIZE_MINIMIZED || cx <= 0 || cy <= 0)
      return;
   pf->cx = cx;
   pf->cy = cy;
   pf->cxFrozen = 0;
   TabStrip_Layout(pf, FALSE);
   if (pf->iActive >= 0) {
      TabStrip_Reveal(pf, pf->iActive);
      RECT rc;
      Frame_ViewRect(pf, &rc);
      View_Show(pf->pTabs[pf->iActive].pv, &rc);
   }
}


static void Frame_OnPaint(HWND hwnd) {

   PFRAME pf = GetFrame(hwnd);
   PAINTSTRUCT ps;
   HDC hdc = BeginPaint(hwnd, &ps);
   if (ps.rcPaint.top < pf->cyStrip)
      TabStrip_Paint(pf, hdc);
   EndPaint(hwnd, &ps);                // the view covers the rest
}


static void Frame_OnDpiChanged(PFRAME pf, int nDpi, const RECT* prc) {

   pf->nDpi = nDpi;
   TabStrip_CreateFonts(pf);
   for (int i = 0; i < pf->cTabs; i++)
      View_SetDpi(pf->pTabs[i].pv, nDpi);
   SetWindowPos(pf->hwnd, NULL, prc->left, prc->top, prc->right - prc->left,
      prc->bottom - prc->top, SWP_NOZORDER | SWP_NOACTIVATE);
   TabStrip_Layout(pf, FALSE);
}


static void Frame_OnGetMinMaxInfo(HWND hwnd, LPMINMAXINFO pmmi) {

   int nDpi = GetDpiForWindow(hwnd);
   pmmi->ptMinTrackSize.x = MulDiv(414, nDpi, 96);
   pmmi->ptMinTrackSize.y = MulDiv(200, nDpi, 96);
}


// Files dropped on the tabs open in new ones
static void Frame_OnDropFiles(HWND hwnd, HDROP hdrop) {

   PFRAME pf = GetFrame(hwnd);
   UINT c = DragQueryFileW(hdrop, 0xFFFFFFFF, NULL, 0);
   int iFirst = pf->cTabs;
   for (UINT i = 0; i < c; i++) {
      WCHAR sz[MAX_PATH];
      VIEWPLACE vp;
      if (DragQueryFileW(hdrop, i, sz, chDIMOF(sz)) > 0) {
         MakePlace(&vp, sz);
         Frame_NewTab(pf, &vp, NULL, pf->cTabs, FALSE);
      }
   }
   DragFinish(hdrop);
   SetForegroundWindow(hwnd);
   Frame_Activate(pf, iFirst);
}


///////////////////////////////////////////////////////////////////////////////
// Commands


static void Frame_OnTabMenu(PFRAME pf, int iTab, POINT pt) {

   BOOL fIt = IsItalian();
   UINT uOthers = MF_STRING | ((pf->cTabs < 2) ? MF_GRAYED : 0);
   UINT uRight = MF_STRING | ((iTab == pf->cTabs - 1) ? MF_GRAYED : 0);
   UINT uReopen = MF_STRING | ((s_cClosed == 0) ? MF_GRAYED : 0);

   HMENU hmenu = CreatePopupMenu();
   AppendMenuW(hmenu, MF_STRING, IDM_NEWTAB,
      fIt ? L"Nuova scheda\tCtrl+N" : L"New Tab\tCtrl+N");
   AppendMenuW(hmenu, MF_STRING, IDM_NEWWINDOW, fIt ?
      L"Nuova finestra\tCtrl+Maiusc+N" : L"New Window\tCtrl+Shift+N");
   AppendMenuW(hmenu, uReopen, IDM_REOPEN, fIt ?
      L"Riapri scheda chiusa\tCtrl+Maiusc+T" :
      L"Reopen Closed Tab\tCtrl+Shift+T");
   AppendMenuW(hmenu, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenu, MF_STRING, IDM_MENU_DUPLICATE,
      fIt ? L"Duplica" : L"Duplicate");
   AppendMenuW(hmenu, uOthers, IDM_MENU_MOVEOUT,
      fIt ? L"Sposta in una nuova finestra" : L"Move to New Window");
   AppendMenuW(hmenu, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenu, MF_STRING, IDM_MENU_CLOSE,
      fIt ? L"Chiudi\tCtrl+W" : L"Close\tCtrl+W");
   AppendMenuW(hmenu, uOthers, IDM_MENU_CLOSEOTHERS,
      fIt ? L"Chiudi le altre schede" : L"Close Other Tabs");
   AppendMenuW(hmenu, uRight, IDM_MENU_CLOSERIGHT,
      fIt ? L"Chiudi le schede a destra" : L"Close Tabs to the Right");

   UINT uAlign = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN :
      TPM_LEFTALIGN;
   PVIEW pv = pf->pTabs[iTab].pv;
   HWND hwnd = pf->hwnd;
   int nCmd = TrackPopupMenuEx(hmenu, uAlign | TPM_TOPALIGN | TPM_RIGHTBUTTON |
      TPM_RETURNCMD, pt.x, pt.y, hwnd, NULL);
   DestroyMenu(hmenu);

   // Another program may have opened a tab meanwhile
   if (nCmd == 0 || Frame_FromHwnd(hwnd) != pf ||
      Frame_FromView(pv, &iTab) != pf)
      return;
   switch (nCmd) {
   case IDM_MENU_DUPLICATE: {
      PVIEW pvNew = View_Duplicate(pv);
      if (pvNew != NULL) {
         if (Frame_AttachView(pf, pvNew, iTab + 1))
            Frame_Activate(pf, iTab + 1);
         else
            View_Destroy(pvNew);
      }
      break;
   }

   case IDM_MENU_MOVEOUT:
      Frame_MoveOut(pf, iTab);
      break;

   case IDM_MENU_CLOSE:
      Frame_CloseTab(pf, iTab, FALSE);
      break;

   case IDM_MENU_CLOSEOTHERS:
   case IDM_MENU_CLOSERIGHT:
      if (nCmd == IDM_MENU_CLOSEOTHERS || pf->iActive > iTab)
         Frame_Activate(pf, iTab);     // stays
      for (int i = pf->cTabs - 1; i >= 0; i--) {
         if (i > iTab || (i < iTab && nCmd == IDM_MENU_CLOSEOTHERS))
            Frame_CloseTab(pf, i, FALSE);
      }
      break;

   default:
      SendMessageW(hwnd, WM_COMMAND, nCmd, 0);
   }
}


// FALSE: not on a tab (DefWindowProc shows the system menu)
static BOOL Frame_OnContextMenu(PFRAME pf, LPARAM lParam) {

   POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
   POINT ptClient = pt;
   int iTab;
   if (lParam == (LPARAM) -1)
      return(FALSE);
   ScreenToClient(pf->hwnd, &ptClient);
   int nPart = TabStrip_HitTest(pf, ptClient.x, ptClient.y, &iTab);
   if (iTab >= 0)
      Frame_OnTabMenu(pf, iTab, pt);
   return(IsClientPart(nPart));
}


static BOOL Frame_OnCommand(PFRAME pf, int nCmd) {

   if (pf->cTabs == 0)
      return(FALSE);
   switch (nCmd) {
   case IDM_NEWTAB:
      Frame_NewTab(pf, &s_vpWelcome, NULL, pf->cTabs, TRUE);
      return(TRUE);

   case IDM_NEWWINDOW:
      Frame_NewWindow(&s_vpWelcome, NULL, pf);
      return(TRUE);

   case IDM_CLOSETAB:
      Frame_CloseTabKey(pf);
      return(TRUE);

   case IDM_REOPEN:
      Frame_ReopenTab(pf);
      return(TRUE);

   case IDM_NEXTTAB:
      Frame_Activate(pf, (pf->iActive + 1) % pf->cTabs);
      return(TRUE);

   case IDM_PREVTAB:
      Frame_Activate(pf, (pf->iActive + pf->cTabs - 1) % pf->cTabs);
      return(TRUE);

   case IDM_MOVELEFT:
   case IDM_MOVERIGHT:
      Frame_MoveTab(pf, pf->iActive, pf->iActive +
         ((nCmd == IDM_MOVELEFT) ? -1 : 1));
      TabStrip_Reveal(pf, pf->iActive);
      return(TRUE);

   case IDM_LASTTAB:
      Frame_Activate(pf, pf->cTabs - 1);
      return(TRUE);
   }
   if (chINRANGE(IDM_TAB1, nCmd, IDM_TAB1 + 7)) {
      Frame_Activate(pf, nCmd - IDM_TAB1);
      return(TRUE);
   }
   if (chINRANGE(IDM_CTX_FIRST, nCmd, IDM_CTX_LAST)) {   // for the document
      SendMessageW(View_Hwnd(pf->pTabs[pf->iActive].pv), WM_COMMAND, nCmd, 0);
      return(TRUE);
   }
   return(FALSE);
}


static void Frame_OnSysCommand(HWND hwnd, UINT cmd, int x, int y) {

   PFRAME pf = GetFrame(hwnd);
   if ((cmd & 0xFFF0) == IDM_ABOUT) {
      if (pf->iActive >= 0)
         About_Show(hwnd, View_Context(pf->pTabs[pf->iActive].pv));
   } else {
      FORWARD_WM_SYSCOMMAND(hwnd, cmd, x, y, DefWindowProcW);
   }
}


///////////////////////////////////////////////////////////////////////////////


static LRESULT WINAPI Frame_WndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
   LPARAM lParam) {

   PFRAME pf = GetFrame(hwnd);
   if (pf == NULL) {
      if (uMsg == WM_NCCREATE) {
         PFRAME* ppf = (PFRAME*) ((LPCREATESTRUCTW) lParam)->lpCreateParams;
         pf = *ppf;
         *ppf = NULL;                  // the window owns it now
         pf->hwnd = hwnd;
         SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) pf);
      }
      return(DefWindowProcW(hwnd, uMsg, wParam, lParam));
   }

   switch (uMsg) {
      HANDLE_MSG(hwnd, WM_CREATE,        Frame_OnCreate);
      HANDLE_MSG(hwnd, WM_DESTROY,       Frame_OnDestroy);
      HANDLE_MSG(hwnd, WM_SIZE,          Frame_OnSize);
      HANDLE_MSG(hwnd, WM_PAINT,         Frame_OnPaint);
      HANDLE_MSG(hwnd, WM_NCHITTEST,     Frame_OnNcHitTest);
      HANDLE_MSG(hwnd, WM_MOUSEMOVE,     Frame_OnMouseMove);
      HANDLE_MSG(hwnd, WM_LBUTTONDOWN,   Frame_OnLButtonDown);
      HANDLE_MSG(hwnd, WM_LBUTTONUP,     Frame_OnLButtonUp);
      HANDLE_MSG(hwnd, WM_MOUSEWHEEL,    Frame_OnMouseWheel);
      HANDLE_MSG(hwnd, WM_SYSCOMMAND,    Frame_OnSysCommand);
      HANDLE_MSG(hwnd, WM_GETMINMAXINFO, Frame_OnGetMinMaxInfo);

   case WM_NCDESTROY:
      Frame_OnNcDestroy(hwnd);
      break;

   case WM_NCCALCSIZE:
      return(Frame_OnNcCalcSize(hwnd, wParam, lParam));

   case WM_NCACTIVATE:
      // -1: nothing to repaint, there is no caption
      return(DefWindowProcW(hwnd, uMsg, wParam, -1));

   case WM_ACTIVATE:
      pf->fActive = (LOWORD(wParam) != WA_INACTIVE);
      if (pf->fActive && pf->cTabs > 0) {
         Frame_LinkFirst(pf);
         Session_Changed();
      }
      TabStrip_Invalidate(pf);
      break;

   case WM_SETFOCUS:
      if (pf->iActive >= 0)
         View_SetFocus(pf->pTabs[pf->iActive].pv);
      return(0);

   case WM_CLOSE:
      if (!IsWindowEnabled(hwnd) || TabDrag_IsActive()) {
         MessageBeep(MB_OK);           // a dialog is open on it
         return(0);
      }
      Session_OnClosing();
      break;

   case WM_MOVE:                       // and WM_SIZE (Frame_OnSize)
      Session_Changed();
      break;

   case WM_ENDSESSION:                 // the process ends after it
      if (wParam)
         Session_OnEnd();
      return(0);

   case WM_ERASEBKGND:
      return(TRUE);

   case WM_TIMER:
      if (wParam == TIMER_STRIP) {
         TabStrip_Animate(pf);
         Frame_UpdateHot(pf);
      }
      return(0);

   case WM_CAPTURECHANGED:
      pf->nPressed = PART_NONE;
      pf->iPressed = -1;
      TabStrip_Invalidate(pf);
      return(0);

   case WM_MOUSELEAVE:
      pf->fTrackLeave = FALSE;
      Frame_OnLeave(pf, FALSE);
      return(0);

   case WM_NCMOUSELEAVE:
      pf->fTrackNcLeave = FALSE;
      if (pf->nPressed == PART_CLOSE || pf->nPressed == PART_MIN ||
         pf->nPressed == PART_MAX)
         pf->nPressed = PART_NONE;
      Frame_OnLeave(pf, TRUE);
      break;

   case WM_NCMOUSEMOVE:
   case WM_NCLBUTTONDOWN:
   case WM_NCLBUTTONDBLCLK:
   case WM_NCLBUTTONUP:
      if (Frame_OnNcMouse(pf, uMsg, (UINT) wParam))
         return(0);
      if (wParam == HTSYSMENU && (uMsg == WM_NCLBUTTONDOWN ||
         uMsg == WM_NCLBUTTONDBLCLK)) {
         Frame_OnIcon(pf, uMsg);
         return(0);
      }
      break;

   case WM_NCRBUTTONUP:
      if (wParam == HTCAPTION || wParam == HTSYSMENU) {
         Frame_OnSystemMenu(pf, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
         return(0);
      }
      break;

   case WM_MBUTTONDOWN:
   case WM_MBUTTONUP:
      Frame_OnMButton(pf, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
         uMsg == WM_MBUTTONDOWN);
      return(0);

   case WM_CONTEXTMENU:
      if ((HWND) wParam == hwnd && Frame_OnContextMenu(pf, lParam))
         return(0);
      break;

   case WM_COMMAND:
      if (HIWORD(wParam) <= 1 && lParam == 0 &&      // menu, accelerator
         Frame_OnCommand(pf, LOWORD(wParam)))
         return(0);
      break;

   case WM_KEYDOWN:                    // the focus is normally in the view
      if (pf->iActive >= 0)
         SendMessageW(View_Hwnd(pf->pTabs[pf->iActive].pv), uMsg, wParam,
            lParam);
      return(0);

   case WM_NOTIFY:
      if (((NMHDR*) lParam)->code == TTN_GETDISPINFOW) {
         NMTTDISPINFOW* pdi = (NMTTDISPINFOW*) lParam;
         pdi->lpszText = (PWSTR) Frame_TipText(pf);
         return(0);
      }
      break;

   case WM_DROPFILES:
      Frame_OnDropFiles(hwnd, (HDROP) wParam);
      return(0);

   case WM_MOVING:
      TabDrag_OnMoving(hwnd);
      break;

   case WM_DPICHANGED:
      Frame_OnDpiChanged(pf, HIWORD(wParam), (const RECT*) lParam);
      return(0);

   case WM_SETTINGCHANGE:
      if (s_nTheme == 0 && lParam != 0 &&
         lstrcmpiW((PCWSTR) lParam, L"ImmersiveColorSet") == 0)
         ApplyTheme();
      break;
   }
   return(DefWindowProcW(hwnd, uMsg, wParam, lParam));
}


///////////////////////////////////////////////////////////////////////////////


BOOL Frame_Init(HINSTANCE hinst) {

   s_hinst = hinst;
   s_nTheme = (int) chMIN(Settings_GetDword(L"Theme", 0), 2);
   ApplyTheme();
   s_haccel = CreateAcceleratorTableW(s_aAccel, chDIMOF(s_aAccel));

   WNDCLASSEXW wc = { sizeof(wc) };
   wc.lpfnWndProc = Frame_WndProc;
   wc.hInstance = hinst;
   wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_MDVIEWER));
   wc.hIconSm = (HICON) LoadImageW(hinst, MAKEINTRESOURCEW(IDI_MDVIEWER),
      IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
      LR_DEFAULTCOLOR);
   wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
   wc.lpszClassName = WNDCLASS_FRAME;
   return(View_RegisterClass(hinst) && RegisterClassExW(&wc) != 0);
}


BOOL Frame_TranslateMessage(MSG* pmsg) {

   if (pmsg->message != WM_KEYDOWN && pmsg->message != WM_SYSKEYDOWN)
      return(FALSE);
   PFRAME pf = Frame_FromHwnd(GetAncestor(pmsg->hwnd, GA_ROOT));
   return(pf != NULL && IsWindowEnabled(pf->hwnd) &&
      TranslateAcceleratorW(pf->hwnd, s_haccel, pmsg));
}


//////////////////////////////// End of File //////////////////////////////////
