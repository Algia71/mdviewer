/******************************************************************************
Module:  Session.c
Notices: MD Viewer
Purpose: The session: the windows and tabs that were open when the program
         ended open again when it starts.

         HKCU\Software\MDViewer, REG_MULTI_SZ "Session", from the window used
         least recently to the one used last:
            W <show> <left> <top> <right> <bottom> <active tab>
            T <ordinal> <permille> <path>     each document of that window
         The rectangle is in workspace coordinates, as in WINDOWPLACEMENT;
         the welcome pages are left out.

         Only the process that serves the others keeps the session (not
         /separate). It is written a moment after every change, so that it
         survives a crash, and when the last window closes. If other
         windows closed just before it (the taskbar's "Close all windows"),
         they all come back, in the order they had before the first one
         closed.
******************************************************************************/


#include "FrameInt.h"
#include <shlwapi.h>
#include <strsafe.h>
#include "Settings.h"


///////////////////////////////////////////////////////////////////////////////


#define SESSION_VALUE    L"Session"
#define SESSION_DELAY    1500          // ms after a change
#define SESSION_GRACE    1000          // ms: windows that close together

#define CCH_WINDOW       64            // a "W" line, with its 0
#define CCH_TAB          (MAX_PATH + 32)

static BOOL      s_fKeep;              // this process keeps the session
static BOOL      s_fEnded;             // Windows ended it: nothing after
static UINT_PTR  s_idTimer;
static PWSTR     s_pszClosing;         // the session when windows began to
static int       s_cchClosing;         //   close (NULL: no document)
static ULONGLONG s_ullClosed;          // when the last of them closed; 0: none


///////////////////////////////////////////////////////////////////////////////
// Saving


// The lines of a window, each one ending with a 0, in psz (room for
// CCH_WINDOW + pf->cTabs * CCH_TAB characters); their length, or 0 if it
// shows no document
static int Session_WindowLines(PFRAME pf, PWSTR psz) {

   WINDOWPLACEMENT wp = { sizeof(wp) };
   if (pf->cTabs == 0 || !GetWindowPlacement(pf->hwnd, &wp))
      return(0);

   int cDocs = 0, iActive = 0;
   for (int i = 0; i < pf->cTabs; i++) {
      if (View_Path(pf->pTabs[i].pv)[0] != 0) {
         if (i <= pf->iActive)
            iActive = cDocs;           // the active tab, or the one before it
         cDocs++;
      }
   }
   if (cDocs == 0)
      return(0);

   BOOL fMax = IsZoomed(pf->hwnd) ||
      (IsIconic(pf->hwnd) && (wp.flags & WPF_RESTORETOMAXIMIZED));
   RECT rc = wp.rcNormalPosition;
   if (!IsZoomed(pf->hwnd) && !IsIconic(pf->hwnd)) {
      // Where it is, also when it is snapped to a side of the screen
      MONITORINFO mi = { sizeof(mi) };
      if (GetWindowRect(pf->hwnd, &rc) && GetMonitorInfoW(
         MonitorFromWindow(pf->hwnd, MONITOR_DEFAULTTONEAREST), &mi))
         OffsetRect(&rc, mi.rcMonitor.left - mi.rcWork.left,
            mi.rcMonitor.top - mi.rcWork.top);
   }
   StringCchPrintfW(psz, CCH_WINDOW, L"W %d %d %d %d %d %d",
      fMax ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL, rc.left, rc.top, rc.right,
      rc.bottom, iActive);
   int cch = lstrlenW(psz) + 1;
   for (int i = 0; i < pf->cTabs; i++) {
      VIEWPLACE vp;
      View_GetPlace(pf->pTabs[i].pv, &vp);
      if (vp.szPath[0] != 0) {
         StringCchPrintfW(psz + cch, CCH_TAB, L"T %d %d %s", vp.nOrdinal,
            vp.nPermille, vp.szPath);
         cch += lstrlenW(psz + cch) + 1;
      }
   }
   return(cch);
}


// All the open windows, from the one used least recently to the one used
// last, as lines (process heap; room for one more 0 at the end); their
// length, 0 if no window shows a document
static int Session_Lines(PWSTR* ppsz) {

   int cFrames = 0, cTabs = 0;
   for (PFRAME pf = Frame_First(); pf != NULL; pf = pf->pNext) {
      cFrames++;
      cTabs += pf->cTabs;
   }
   SIZE_T cchMax = (SIZE_T) cFrames * CCH_WINDOW + (SIZE_T) cTabs * CCH_TAB +
      1;
   PWSTR psz = (PWSTR) HeapAlloc(GetProcessHeap(), 0, cchMax * sizeof(WCHAR));
   PFRAME* apf = (PFRAME*) HeapAlloc(GetProcessHeap(), 0,
      (cFrames + 1) * sizeof(PFRAME));
   int cch = 0;
   if (psz != NULL && apf != NULL) {
      int n = 0;
      for (PFRAME pf = Frame_First(); pf != NULL; pf = pf->pNext)
         apf[n++] = pf;                // the window used last first
      while (n-- > 0)
         cch += Session_WindowLines(apf[n], psz + cch);
   }
   if (apf != NULL)
      HeapFree(GetProcessHeap(), 0, apf);
   if (cch == 0 && psz != NULL) {
      HeapFree(GetProcessHeap(), 0, psz);
      psz = NULL;
   }
   *ppsz = psz;
   return(cch);
}


static void Session_Write(PWSTR psz, int cch) {

   if (cch == 0 || psz == NULL) {
      RegDeleteKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, SESSION_VALUE);
   } else {
      psz[cch++] = 0;
      RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, SESSION_VALUE,
         REG_MULTI_SZ, psz, cch * sizeof(WCHAR));
   }
}


static void Session_ForgetClosing(void) {

   if (s_pszClosing != NULL)
      HeapFree(GetProcessHeap(), 0, s_pszClosing);
   s_pszClosing = NULL;
   s_cchClosing = 0;
   s_ullClosed = 0;
}


static void Session_Save(void) {

   if (s_idTimer != 0) {
      KillTimer(NULL, s_idTimer);
      s_idTimer = 0;
   }
   BOOL fAny = FALSE;
   for (PFRAME pf = Frame_First(); pf != NULL; pf = pf->pNext)
      fAny |= (pf->cTabs > 0);
   if (!s_fKeep || s_fEnded || !fAny)
      return;                          // the last window wrote it as it closed
   PWSTR psz;
   int cch = Session_Lines(&psz);
   Session_Write(psz, cch);
   if (psz != NULL)
      HeapFree(GetProcessHeap(), 0, psz);
   if (s_ullClosed != 0 && GetTickCount64() - s_ullClosed > SESSION_GRACE)
      Session_ForgetClosing();
}


static VOID CALLBACK Session_OnTimer(HWND hwnd, UINT uMsg, UINT_PTR idEvent,
   DWORD dwTime) {

   UNREFERENCED_PARAMETER(hwnd);
   UNREFERENCED_PARAMETER(uMsg);
   UNREFERENCED_PARAMETER(idEvent);
   UNREFERENCED_PARAMETER(dwTime);
   if (!TabDrag_IsActive())            // a tab may be in no window now
      Session_Save();
}


void Session_Changed(void) {

   if (s_fKeep && !s_fEnded)
      s_idTimer = SetTimer(NULL, s_idTimer, SESSION_DELAY, Session_OnTimer);
}


// The first of the windows that close together takes a picture of the
// session; if the last one follows, the picture is the session. WM_CLOSE:
// before Windows activates another window, which would then be the one
// used last.
void Session_OnClosing(void) {

   if (!s_fKeep || s_fEnded)
      return;
   ULONGLONG ullNow = GetTickCount64();
   if (s_ullClosed == 0 || ullNow - s_ullClosed > SESSION_GRACE) {
      Session_ForgetClosing();
      s_cchClosing = Session_Lines(&s_pszClosing);
   }
   s_ullClosed = ullNow;
}


void Session_OnClose(PFRAME pf) {

   if (!s_fKeep || s_fEnded || pf->cTabs == 0)
      return;
   Session_OnClosing();                // if it had no WM_CLOSE

   BOOL fLast = TRUE;
   for (PFRAME pfOther = Frame_First(); pfOther != NULL;
      pfOther = pfOther->pNext) {
      if (pfOther != pf && pfOther->cTabs > 0)
         fLast = FALSE;
   }
   if (fLast) {
      if (s_idTimer != 0) {
         KillTimer(NULL, s_idTimer);
         s_idTimer = 0;
      }
      Session_Write(s_pszClosing, s_cchClosing);
      Session_ForgetClosing();
   } else {
      Session_Changed();               // without it, unless the others follow
   }
}


void Session_OnEnd(void) {

   if (!s_fEnded) {
      Session_Save();
      s_fEnded = TRUE;
   }
}


///////////////////////////////////////////////////////////////////////////////
// Restoring


static PCWSTR ReadInt(PCWSTR p, int* pn) {

   PWSTR pEnd;
   *pn = (int) wcstol(p, &pEnd, 10);
   return((*pEnd == L' ') ? pEnd + 1 : pEnd);
}


// A file that is gone does not come back. Files on the network are not
// looked for: a server that does not answer could keep the program waiting;
// their tabs say what is wrong, and load when the file can be read.
static BOOL MayExist(PCWSTR pszPath) {

   if (PathIsUNCW(pszPath))
      return(TRUE);
   if (pszPath[0] == 0 || pszPath[1] != L':' || pszPath[2] != L'\\')
      return(FALSE);                   // not a full path
   WCHAR szRoot[] = { pszPath[0], L':', L'\\', 0 };
   if (GetDriveTypeW(szRoot) == DRIVE_REMOTE)
      return(TRUE);
   DWORD dwAttr = GetFileAttributesW(pszPath);
   return(dwAttr != INVALID_FILE_ATTRIBUTES &&
      (dwAttr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}


// A hidden window from a "W" line
static PFRAME Session_NewWindow(PCWSTR p, int* piActive, int* pnShow) {

   int an[6];
   for (int i = 0; i < chDIMOF(an); i++)
      p = ReadInt(p, &an[i]);
   PFRAME pf = Frame_Create();
   if (pf == NULL)
      return(NULL);
   RECT rc;
   WINDOWPLACEMENT wp = { sizeof(wp) };
   SetRect(&rc, an[1], an[2], an[3], an[4]);
   if (IsRectEmpty(&rc) || !GetWindowPlacement(pf->hwnd, &wp)) {
      *pnShow = Frame_PlaceWindow(pf, NULL);
   } else {
      wp.rcNormalPosition = rc;        // Windows brings it back onto a screen
      wp.showCmd = SW_HIDE;
      wp.flags = 0;
      SetWindowPlacement(pf->hwnd, &wp);
      *pnShow = (an[0] == SW_SHOWMAXIMIZED) ? SW_SHOWMAXIMIZED :
         SW_SHOWNORMAL;
   }
   *piActive = an[5];
   return(pf);
}


// A tab from a "T" line: its file loads when it is first shown
static void Session_NewTab(PFRAME pf, PCWSTR p) {

   VIEWPLACE vp;
   p = ReadInt(p, &vp.nOrdinal);
   p = ReadInt(p, &vp.nPermille);
   if (FAILED(StringCchCopyW(vp.szPath, chDIMOF(vp.szPath), p)) ||
      !MayExist(vp.szPath))
      return;
   PVIEW pv = View_Create(pf->hwnd, &vp, NULL);
   if (pv != NULL && !Frame_AttachView(pf, pv, pf->cTabs))
      View_Destroy(pv);
}


static void Session_ShowWindow(PFRAME pf, int iActive, int nShow) {

   if (pf == NULL)
      return;
   if (pf->cTabs == 0) {               // none of its files is left
      DestroyWindow(pf->hwnd);
      return;
   }
   iActive = chCLAMP(iActive, 0, pf->cTabs - 1);
   TabStrip_Layout(pf, FALSE);         // the tabs in their places at once
   if (View_IsSlow(pf->pTabs[iActive].pv)) {
      ShowWindow(pf->hwnd, nShow);     // the window shows up before the file
      UpdateWindow(pf->hwnd);
   }
   Frame_Activate(pf, iActive);
   ShowWindow(pf->hwnd, nShow);
   // Above the windows restored before it, even if Windows does not let it
   // come to the foreground
   SetWindowPos(pf->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE |
      SWP_NOACTIVATE);
   SetForegroundWindow(pf->hwnd);
   UpdateWindow(pf->hwnd);
}


void Session_Restore(void) {

   DWORD cb = 0;
   if (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, SESSION_VALUE,
      RRF_RT_REG_MULTI_SZ, NULL, NULL, &cb) == ERROR_SUCCESS &&
      cb > 0 && cb < 16 * 1024 * 1024) {
      PWSTR psz = (PWSTR) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
         cb + 2 * sizeof(WCHAR));
      if (psz != NULL && RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS,
         SESSION_VALUE, RRF_RT_REG_MULTI_SZ, NULL, psz, &cb) == ERROR_SUCCESS) {
         PFRAME pf = NULL;
         int iActive = 0, nShow = SW_SHOWNORMAL;
         for (PCWSTR p = psz; *p != 0; p += lstrlenW(p) + 1) {
            if (p[0] == L'W' && p[1] == L' ') {
               Session_ShowWindow(pf, iActive, nShow);
               pf = Session_NewWindow(p + 2, &iActive, &nShow);
            } else if (p[0] == L'T' && p[1] == L' ' && pf != NULL) {
               Session_NewTab(pf, p + 2);
            }
         }
         Session_ShowWindow(pf, iActive, nShow);
      }
      if (psz != NULL)
         HeapFree(GetProcessHeap(), 0, psz);
   }
   s_fKeep = TRUE;
}


//////////////////////////////// End of File //////////////////////////////////
