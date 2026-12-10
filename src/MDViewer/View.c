/******************************************************************************
Module:  View.c
Notices: MD Viewer
Purpose: A view (see View.h). Nothing but the document is shown: no menu, no
         toolbar, no scroll bar. A thin scroll thumb and a zoom indicator
         fade in only while they are relevant.

         Mouse wheel, arrows, Page Up/Down, Space, Home/End    scroll
         Ctrl+wheel, Ctrl++, Ctrl+-, Ctrl+0                    zoom
         Drag, 2/3/4 clicks (word, paragraph, table),
         Shift+click, Ctrl+A                                   select
         Ctrl+C (formatted + plain), Ctrl+Shift+C (Markdown)   copy
         Ctrl+F, F3 / Shift+F3 (Esc closes the find bar)       find
         Click a link, Backspace / Alt+Left / Alt+Right        navigate
         Ctrl+click or middle-click a link                     in a new tab
         Shift+click a link                                    in a new window
         F5 reload, Ctrl+O open, Ctrl+P print, Ctrl+T theme    misc
******************************************************************************/


#include "View.h"
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <commctrl.h>
#include <math.h>
#include <strsafe.h>
#include "FindBar.h"
#include "Frame.h"
#include "Gfx.h"
#include "MdAssoc.h"
#include "Print.h"
#include "Resource.h"
#include "Settings.h"


///////////////////////////////////////////////////////////////////////////////


#define WNDCLASS_VIEW     APP_ID L".View"

#define TIMER_ANIM        1
#define TIMER_WATCH       2
#define TIMER_DRAG        3

#define IDM_CTX_PRINT     201         // context menu (WM_COMMAND)
#define IDM_CTX_COPY      202
#define IDM_CTX_COPYMD    203
#define IDM_CTX_SELECTALL 204
#define IDM_CTX_FIND      205
#define IDM_CTX_RELOAD    206
#define IDM_CTX_ZOOMIN    207
#define IDM_CTX_ZOOMOUT   208
#define IDM_CTX_ZOOMRESET 209
#define IDM_CTX_THEME     210

#define MAX_HISTORY       32
#define MAX_FILE_SIZE     (16 * 1024 * 1024)   // about 4 s to show, 700 MB
#define SLOW_FILE_SIZE    (1024 * 1024)        // shows the window first

static const int s_anZoom[] = {
   50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300
};
#define ZOOM_DEFAULT      5

// How to open a link
#define OPEN_HERE         0
#define OPEN_TAB          1           // Ctrl, middle button
#define OPEN_WINDOW       2           // Shift


///////////////////////////////////////////////////////////////////////////////


struct VIEW {
   HWND      hwnd;
   BOOL      fShown;                    // the active tab of its frame
   BOOL      fPending;                  // vpPending loads when shown
   VIEWPLACE vpPending;
   WCHAR     szFragment[256];           //   at this heading
   FINDBAR   fb;
   MDCONTEXT ctx;
   MDLAYOUT  lay;
   PMDDOC    pdoc;
   double    dLayoutScale;              // scale the display list was built at

   WCHAR     szPath[MAX_PATH];          // shown file, "" for the welcome page
   BOOL      fFileOk;                   // last read succeeded
   BOOL      fLayoutFailed;             // out of memory in MdLayout_Build
   BOOL      fPrinting;                 // the printer is using pdoc
   FILETIME  ftWrite;
   ULONGLONG cbFile;

   int       nDpi;
   int       iZoom;
   HFONT     hfontUi;

   int       cxClient, cyClient;
   int       cxContent, xContent;       // document column
   int       cyTop, cyBottom;           // document margins
   double    dY, dYTarget;              // scroll position (smooth)
   LARGE_INTEGER liFreq, liLast;
   BOOL      fAnimating;

   HDC       hdcBack;                   // back buffer
   HBITMAP   hbmBack;
   HGDIOBJ   hbmBackOld;
   int       cxBack, cyBack;

   double    dThumbAlpha;               // overlay scroll thumb
   DWORD     dwThumbUntil;
   BOOL      fThumbHot, fThumbDrag;
   int       dyThumbGrab;
   double    dPillAlpha;                // transient indicator (zoom, copy)
   DWORD     dwPillUntil;
   WCHAR     szPill[32];

   int       iHoverLink;
   BOOL      fTrackLeave;
   BOOL      fSelecting;
   int       nSelMode;                  // 1 characters, 2 words, 3 blocks,
                                        //   4 tables
   BOOL      fHasAnchor;
   MDPOS     posAnchor0, posAnchor1;    // unit the selection started from
   MDPOS     selStart, selEnd;
   DWORD     dwLastClick;
   POINT     ptLastClick;
   int       cClicks;
   int       iDownLink, iMiddleLink;    // pressed links
   POINT     ptDown;
   int       nZoomAccum;

   PMDRANGE  pFind;                     // find matches (process heap)
   int       cFind;
   int       iFindCurrent;              // -1: none
   MDPOS     posFind;                   // start of the current match, kept
   BOOL      fFindHasPos;               //   while the query is edited

   VIEWPLACE aBack[MAX_HISTORY];
   int       cBack;
   VIEWPLACE aFwd[MAX_HISTORY];
   int       cFwd;
};


static HINSTANCE s_hinst;
static int       s_iZoom;              // of new views: the last one the user set


static __inline PVIEW GetView(HWND hwnd) {

   return((PVIEW) GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}


// Dialogs and other programs' windows belong to the frame
static HWND FrameOf(PVIEW pv) {

   return(GetAncestor(pv->hwnd, GA_ROOT));
}


///////////////////////////////////////////////////////////////////////////////
// Small helpers


static int Dpi(PVIEW pv, int n) {

   return(MulDiv(n, pv->nDpi, 96));
}


static int Em(PVIEW pv, double d) {

   return((int) (pv->ctx.nEm * d + 0.5));
}


static double ZoomScale(PVIEW pv) {

   return(s_anZoom[pv->iZoom] / 100.0 * pv->nDpi / 96.0);
}


static int ScrollMax(PVIEW pv) {

   return(chMAX(0, pv->lay.cy + pv->cyTop + pv->cyBottom - pv->cyClient));
}


static int ScrollY(PVIEW pv) {

   return((int) floor(pv->dY + 0.5));
}


// Client coordinates -> document (display list) coordinates
static int DocX(PVIEW pv, int x) {

   return(x - pv->xContent);
}


static int DocY(PVIEW pv, int y) {

   return(y + ScrollY(pv) - pv->cyTop);
}


static int LineStep(PVIEW pv) {

   return(Em(pv, 2.0));
}


static int PageStep(PVIEW pv) {

   return(chMAX(pv->cyClient - Em(pv, 3.0), pv->cyClient / 2));
}


static BOOL HasSelection(PVIEW pv) {

   return(MdPos_Compare(&pv->selStart, &pv->selEnd) < 0);
}


static void Invalidate(PVIEW pv) {

   InvalidateRect(pv->hwnd, NULL, FALSE);
}


///////////////////////////////////////////////////////////////////////////////
// Animation: smooth scrolling and overlay fades share one timer


static void View_StartAnim(PVIEW pv) {

   if (!pv->fAnimating) {
      QueryPerformanceCounter(&pv->liLast);
      SetTimer(pv->hwnd, TIMER_ANIM, 8, NULL);
      pv->fAnimating = TRUE;
   }
}


static void View_ShowThumb(PVIEW pv) {

   if (ScrollMax(pv) > 0) {
      pv->dwThumbUntil = GetTickCount() + 900;
      View_StartAnim(pv);
   }
}


static void View_ShowPill(PVIEW pv, PCWSTR pszText) {

   StringCchCopyW(pv->szPill, chDIMOF(pv->szPill), pszText);
   pv->dwPillUntil = GetTickCount() + 1100;
   pv->dPillAlpha = 1.0;
   View_StartAnim(pv);
   Invalidate(pv);
}


static void View_UpdateHover(PVIEW pv, int x, int y);


static BOOL Approach(double* pd, double dTarget, double dStep) {

   if (*pd == dTarget)
      return(FALSE);
   if (*pd < dTarget)
      *pd = chMIN(dTarget, *pd + dStep);
   else
      *pd = chMAX(dTarget, *pd - dStep);
   return(TRUE);
}


static void View_Animate(PVIEW pv) {

   LARGE_INTEGER li;
   QueryPerformanceCounter(&li);
   double dt = (double) (li.QuadPart - pv->liLast.QuadPart) /
      (double) pv->liFreq.QuadPart;
   pv->liLast = li;
   dt = chCLAMP(dt, 0.001, 0.05);

   DWORD dwNow = GetTickCount();
   BOOL fPaint = FALSE, fScrolled = FALSE;

   double d = pv->dYTarget - pv->dY;
   if (d != 0) {
      if (fabs(d) <= 0.5)
         pv->dY = pv->dYTarget;
      else
         pv->dY += d * (1.0 - exp(-dt / 0.055));
      fPaint = fScrolled = TRUE;
   }

   BOOL fThumbOn = ((int) (pv->dwThumbUntil - dwNow) > 0) || pv->fThumbHot ||
      pv->fThumbDrag;
   fPaint |= Approach(&pv->dThumbAlpha, fThumbOn ? 1.0 : 0.0,
      dt / (fThumbOn ? 0.12 : 0.40));
   BOOL fPillOn = ((int) (pv->dwPillUntil - dwNow) > 0);
   fPaint |= Approach(&pv->dPillAlpha, fPillOn ? 1.0 : 0.0, dt / 0.30);

   if (fPaint)
      Invalidate(pv);
   if (fScrolled && pv->fTrackLeave && !pv->fSelecting) {
      POINT pt;
      GetCursorPos(&pt);
      ScreenToClient(pv->hwnd, &pt);
      View_UpdateHover(pv, pt.x, pt.y);
   }

   BOOL fBusy = (pv->dY != pv->dYTarget) || fThumbOn || fPillOn ||
      pv->dThumbAlpha > 0 || pv->dPillAlpha > 0;
   if (!fBusy) {
      KillTimer(pv->hwnd, TIMER_ANIM);
      pv->fAnimating = FALSE;
   }
}


static void View_ScrollTo(PVIEW pv, double y, BOOL fSmooth) {

   y = chCLAMP(y, 0.0, (double) ScrollMax(pv));
   pv->dYTarget = y;
   if (!fSmooth) {
      pv->dY = y;
      Invalidate(pv);
   }
   View_ShowThumb(pv);
   View_StartAnim(pv);
}


static void View_ScrollBy(PVIEW pv, double dy) {

   View_ScrollTo(pv, pv->dYTarget + dy, TRUE);
}


///////////////////////////////////////////////////////////////////////////////
// Layout


static void View_Metrics(PVIEW pv) {

   int cxSide = Em(pv, 2.4);
   pv->cyTop = Em(pv, 1.8);
   pv->cyBottom = Em(pv, 3.0);
   pv->cxContent = chMIN(Em(pv, 52.0), pv->cxClient - 2 * cxSide);
   pv->cxContent = chMAX(pv->cxContent, Em(pv, 8.0));
   pv->xContent = chMAX(0, (pv->cxClient - pv->cxContent) / 2);
}


// Window space around the column that wide code blocks may use (display
// list coordinates), clear of the window edges and of the scroll thumb
static void View_LayoutRoom(PVIEW pv, int* pxMin, int* pxMax) {

   int cxMargin = Em(pv, 1.2);
   *pxMin = chMIN(0, cxMargin - pv->xContent);
   *pxMax = chMAX(pv->cxContent, pv->cxClient - pv->xContent - cxMargin);
}


// Rebuilds the display list; the document point at client y = yKeep stays
// where it is on screen (zoom at the mouse, resize keeps the top line)
static void View_Relayout(PVIEW pv, int yKeep) {

   int nOrdinal = -1, nPermille = 0;
   if (pv->lay.pItems != NULL) {
      int yDoc = DocY(pv, yKeep);
      if (yDoc > 0)
         MdLayout_GetAnchor(&pv->lay, yDoc, &nOrdinal, &nPermille);
   }

   View_Metrics(pv);
   MdLayout_Free(&pv->lay);
   pv->fLayoutFailed = FALSE;
   if (pv->pdoc != NULL && pv->cxClient > 0) {
      int xMin, xMax;
      View_LayoutRoom(pv, &xMin, &xMax);
      pv->fLayoutFailed = !MdLayout_Build(&pv->lay, pv->pdoc, &pv->ctx,
         pv->cxContent, xMin, xMax);
   }
   pv->dLayoutScale = pv->ctx.dScale;

   if (nOrdinal >= 0)
      pv->dY = MdLayout_AnchorY(&pv->lay, nOrdinal, nPermille) + pv->cyTop -
         yKeep;
   pv->dY = chCLAMP(pv->dY, 0.0, (double) ScrollMax(pv));
   pv->dYTarget = pv->dY;
   pv->iHoverLink = -1;
   Invalidate(pv);
}


static void View_SetZoom(PVIEW pv, int iZoom, int yKeep) {

   WCHAR sz[16];
   iZoom = chCLAMP(iZoom, 0, (int) chDIMOF(s_anZoom) - 1);
   if (iZoom != pv->iZoom) {
      pv->iZoom = iZoom;
      MdCtx_SetScale(&pv->ctx, ZoomScale(pv));
      View_Relayout(pv, yKeep);
   }
   s_iZoom = iZoom;
   Settings_SetDword(L"Zoom", s_anZoom[iZoom]);
   StringCchPrintfW(sz, chDIMOF(sz), L"%d%%", s_anZoom[pv->iZoom]);
   View_ShowPill(pv, sz);
}


static void View_CreateUiFont(PVIEW pv) {

   if (pv->hfontUi != NULL)
      DeleteObject(pv->hfontUi);
   pv->hfontUi = CreateFontW(-Dpi(pv, 13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE,
      FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_NATURAL_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}


void View_ApplyTheme(PVIEW pv, BOOL fDark) {

   MdCtx_SetTheme(&pv->ctx, fDark);
   if (FindBar_Edit(&pv->fb) != NULL)
      InvalidateRect(FindBar_Edit(&pv->fb), NULL, TRUE);
   Invalidate(pv);
}


///////////////////////////////////////////////////////////////////////////////
// Documents


static PBYTE ReadWholeFile(PCWSTR pszPath, DWORD* pcb, FILETIME* pft,
   DWORD* pdwErr) {

   HANDLE hfile = CreateFileW(pszPath, GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
      OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
   if (hfile == INVALID_HANDLE_VALUE) {
      *pdwErr = GetLastError();
      return(NULL);
   }

   PBYTE pb = NULL;
   LARGE_INTEGER liSize;
   *pdwErr = ERROR_SUCCESS;
   if (!GetFileSizeEx(hfile, &liSize) || !GetFileTime(hfile, NULL, NULL, pft)) {
      *pdwErr = GetLastError();
   } else if (liSize.QuadPart > MAX_FILE_SIZE) {
      *pdwErr = ERROR_FILE_TOO_LARGE;
   } else {
      DWORD cb = (DWORD) liSize.QuadPart, cbRead = 0;
      pb = (PBYTE) HeapAlloc(GetProcessHeap(), 0, (SIZE_T) cb + 1);
      if (pb == NULL) {
         *pdwErr = ERROR_NOT_ENOUGH_MEMORY;
      } else if (!ReadFile(hfile, pb, cb, &cbRead, NULL)) {
         *pdwErr = GetLastError();
         HeapFree(GetProcessHeap(), 0, pb);
         pb = NULL;
      } else {
         *pcb = cbRead;
      }
   }
   CloseHandle(hfile);
   return(pb);
}


// Binary files (programs, images, archives...) have NUL bytes near the start;
// text never does, unless it is UTF-16 (which starts with a byte order mark)
static BOOL IsBinary(const BYTE* pb, DWORD cb) {

   if (cb >= 2 && ((pb[0] == 0xFF && pb[1] == 0xFE) ||
      (pb[0] == 0xFE && pb[1] == 0xFF)))
      return(FALSE);
   return(memchr(pb, 0, chMIN(cb, 64 * 1024)) != NULL);
}


static PMDDOC MakeErrorDoc(PCWSTR pszPath, DWORD dwErr) {

   WCHAR szMsg[512] = L"", sz[1536];
   if (dwErr == ERROR_BAD_FORMAT) {             // see IsBinary
      StringCchPrintfW(sz, chDIMOF(sz),
         L"# This is not a text file\n\n`%s`\n\nIt contains binary data, or "
         L"text in an encoding MD Viewer does not read (it reads UTF-8, "
         L"UTF-16 with a byte order mark and the Windows code page).\n",
         pszPath);
   } else if (dwErr == ERROR_FILE_TOO_LARGE) {
      WIN32_FILE_ATTRIBUTE_DATA fad;
      ULONGLONG cb = 0;
      if (GetFileAttributesExW(pszPath, GetFileExInfoStandard, &fad))
         cb = ((ULONGLONG) fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
      WCHAR szSize[32];
      StrFormatByteSizeW((LONGLONG) cb, szSize, chDIMOF(szSize));
      StringCchPrintfW(sz, chDIMOF(sz),
         L"# This file is too big\n\n`%s`\n\nIt is %s: MD Viewer opens "
         L"Markdown files up to %d MB.\n", pszPath, szSize,
         MAX_FILE_SIZE / (1024 * 1024));
   } else {
      FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
         NULL, dwErr, 0, szMsg, chDIMOF(szMsg), NULL);
      StringCchPrintfW(sz, chDIMOF(sz),
         L"# Cannot open this file\n\n`%s`\n\n%s\n", pszPath, szMsg);
   }
   return(MdDoc_FromText(sz, lstrlenW(sz), NULL));
}


// Replaces the {{ASSOC}} line of the welcome page
static const WCHAR s_szAssocDone[] =
   L"Markdown files (**.md**, **.markdown**) open in MD Viewer when you "
   L"double-click them in Explorer.";

static const WCHAR s_szAssocTodo[] =
   L"MD Viewer is registered for Markdown files, but Windows still opens "
   L"**.md** files with another app. Only you can change that:\n\n"
   L"1. In Explorer, right-click any .md file and choose **Open with** "
   L"\x203A **Choose another app**.\n"
   L"2. Select **MD Viewer** and tick **Always use this app to open .md "
   L"files**.\n"
   L"3. Press **OK**.\n\n"
   L"Or open [Settings \x203A Default apps](ms-settings:defaultapps) "
   L"\x203A *Choose default apps by file type* \x203A **.md**. "
   L"Press **F5** here to check.";


// Replaces the first pszMark in *ppsz (process heap) with pszWith
static void ReplaceMark(PWSTR* ppsz, int* pcch, PCWSTR pszMark,
   PCWSTR pszWith) {

   PWSTR pszAt = StrStrW(*ppsz, pszMark);
   if (pszAt == NULL)
      return;
   int cchHead = (int) (pszAt - *ppsz), cchMark = lstrlenW(pszMark);
   int cchWith = lstrlenW(pszWith), cchTail = *pcch - cchHead - cchMark;
   int cchNew = cchHead + cchWith + cchTail;
   PWSTR psz = (PWSTR) HeapAlloc(GetProcessHeap(), 0,
      ((SIZE_T) cchNew + 1) * sizeof(WCHAR));
   if (psz == NULL)
      return;
   CopyMemory(psz, *ppsz, cchHead * sizeof(WCHAR));
   CopyMemory(psz + cchHead, pszWith, cchWith * sizeof(WCHAR));
   CopyMemory(psz + cchHead + cchWith, pszAt + cchMark,
      cchTail * sizeof(WCHAR));
   psz[cchNew] = 0;
   HeapFree(GetProcessHeap(), 0, *ppsz);
   *ppsz = psz;
   *pcch = cchNew;
}


static PMDDOC LoadWelcome(void) {

   WCHAR szDir[MAX_PATH];
   GetModuleFileNameW(NULL, szDir, chDIMOF(szDir));
   PathRemoveFileSpecW(szDir);

   HRSRC hrsrc = FindResourceW(s_hinst, MAKEINTRESOURCEW(IDR_WELCOME),
      MAKEINTRESOURCEW(10) /* RT_RCDATA */);
   HGLOBAL hg = (hrsrc != NULL) ? LoadResource(s_hinst, hrsrc) : NULL;
   PCSTR pb = (hg != NULL) ? (PCSTR) LockResource(hg) : NULL;
   int cb = (pb != NULL) ? (int) SizeofResource(s_hinst, hrsrc) : 0;
   if (cb >= 3 && (BYTE) pb[0] == 0xEF && (BYTE) pb[1] == 0xBB &&
      (BYTE) pb[2] == 0xBF) {
      pb += 3;
      cb -= 3;
   }
   int cch = (cb > 0) ? MultiByteToWideChar(CP_UTF8, 0, pb, cb, NULL, 0) : 0;
   if (cch <= 0)
      return(MdDoc_FromText(L"# MD Viewer\n", 12, szDir));

   PWSTR psz = (PWSTR) HeapAlloc(GetProcessHeap(), 0,
      ((SIZE_T) cch + 1) * sizeof(WCHAR));
   if (psz == NULL)
      return(NULL);
   MultiByteToWideChar(CP_UTF8, 0, pb, cb, psz, cch);
   psz[cch] = 0;

   PWSTR pszRecent = Recent_Markdown();
   ReplaceMark(&psz, &cch, L"{{ASSOC}}",
      MdAssoc_IsDefault() ? s_szAssocDone : s_szAssocTodo);
   ReplaceMark(&psz, &cch, L"{{RECENT}}",
      (pszRecent != NULL) ? pszRecent : L"");
   if (pszRecent != NULL)
      HeapFree(GetProcessHeap(), 0, pszRecent);
   PMDDOC pdoc = MdDoc_FromText(psz, cch, szDir);
   HeapFree(GetProcessHeap(), 0, psz);

   // The program icon next to the title: <img src="mdviewer:icon">
   HICON hicon = NULL;
   if (pdoc != NULL && SUCCEEDED(LoadIconWithScaleDown(s_hinst,
      MAKEINTRESOURCEW(IDI_MDVIEWER), 256, 256, &hicon))) {
      MdDoc_SetImageIcon(pdoc, L"mdviewer:icon", hicon);
      DestroyIcon(hicon);
   }
   return(pdoc);
}


static void View_FindRun(PVIEW pv, BOOL fRestart, BOOL fScroll);


// Shows a file (full path), or the welcome page for ""
static void View_Load(PVIEW pv, PCWSTR pszPath) {

   PMDDOC pdoc = NULL;
   WCHAR szPath[MAX_PATH];
   StringCchCopyW(szPath, chDIMOF(szPath), pszPath);
   BOOL fSamePath = (lstrcmpiW(szPath, pv->szPath) == 0);

   pv->fFileOk = FALSE;
   HCURSOR hcurOld = NULL;
   if (szPath[0] == 0) {
      pdoc = LoadWelcome();
   } else {
      POINT pt;                         // big files take a while
      GetCursorPos(&pt);
      if (GetAncestor(WindowFromPoint(pt), GA_ROOT) == FrameOf(pv))
         hcurOld = SetCursor(LoadCursorW(NULL, IDC_WAIT));
      DWORD cb = 0, dwErr = ERROR_SUCCESS;
      FILETIME ft;
      PBYTE pb = ReadWholeFile(szPath, &cb, &ft, &dwErr);
      if (pb != NULL) {
         WCHAR szDir[MAX_PATH];
         StringCchCopyW(szDir, chDIMOF(szDir), szPath);
         PathRemoveFileSpecW(szDir);
         if (IsBinary(pb, cb))
            dwErr = ERROR_BAD_FORMAT;
         else
            pdoc = MdDoc_FromBytes(pb, cb, szDir);
         HeapFree(GetProcessHeap(), 0, pb);
         pv->ftWrite = ft;
         pv->cbFile = cb;
         pv->fFileOk = TRUE;
         if (pdoc == NULL && dwErr == ERROR_SUCCESS)
            dwErr = ERROR_NOT_ENOUGH_MEMORY;
      }
      if (pdoc == NULL)
         pdoc = MakeErrorDoc(szPath, dwErr);
      else if (!fSamePath)
         Recent_Add(szPath);           // not on reloads: keeps the order
   }

   MdLayout_Free(&pv->lay);
   MdDoc_Destroy(pv->pdoc);
   pv->pdoc = pdoc;
   StringCchCopyW(pv->szPath, chDIMOF(pv->szPath), szPath);
   ZeroMemory(&pv->selStart, sizeof(pv->selStart));
   ZeroMemory(&pv->selEnd, sizeof(pv->selEnd));
   pv->fHasAnchor = FALSE;
   pv->iHoverLink = -1;
   pv->dY = pv->dYTarget = 0;

   RECT rc;
   GetClientRect(pv->hwnd, &rc);
   if (rc.right > 0 && rc.bottom > 0) {
      pv->cxClient = rc.right;
      pv->cyClient = rc.bottom;
   }
   View_Relayout(pv, 0);
   if (pv->fLayoutFailed && szPath[0] != 0) {
      // No memory for the page of a huge file: say so, not an empty window
      pdoc = MakeErrorDoc(szPath, ERROR_NOT_ENOUGH_MEMORY);
      if (pdoc != NULL) {
         MdDoc_Destroy(pv->pdoc);
         pv->pdoc = pdoc;
         View_Relayout(pv, 0);
      }
   }
   Frame_OnViewChanged(pv);
   View_FindRun(pv, !fSamePath, FALSE);    // matches of the new text
   if (hcurOld != NULL)
      SetCursor(hcurOld);
}


static void View_Reload(PVIEW pv) {

   double dY = pv->dYTarget;
   int cBack = pv->cBack, cFwd = pv->cFwd;
   View_Load(pv, pv->szPath);
   pv->cBack = cBack;
   pv->cFwd = cFwd;
   pv->dY = pv->dYTarget = chCLAMP(dY, 0.0, (double) ScrollMax(pv));
   Invalidate(pv);
}


// Auto-reload: the file changed on disk (or became readable)
static void View_CheckFile(PVIEW pv) {

   WIN32_FILE_ATTRIBUTE_DATA fad;
   if (pv->fPrinting || pv->szPath[0] == 0 ||
      !GetFileAttributesExW(pv->szPath, GetFileExInfoStandard, &fad))
      return;
   ULONGLONG cb = ((ULONGLONG) fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
   if (pv->fFileOk && cb == pv->cbFile &&
      CompareFileTime(&fad.ftLastWriteTime, &pv->ftWrite) == 0)
      return;
   if (!pv->fFileOk) {
      DWORD cbRead, dwErr;
      FILETIME ft;
      PBYTE pb = ReadWholeFile(pv->szPath, &cbRead, &ft, &dwErr);
      if (pb == NULL)
         return;                       // still unreadable
      HeapFree(GetProcessHeap(), 0, pb);
   }
   View_Reload(pv);
}


///////////////////////////////////////////////////////////////////////////////
// History and navigation


static void View_SaveEntry(PVIEW pv, PVIEWPLACE pe) {

   StringCchCopyW(pe->szPath, chDIMOF(pe->szPath), pv->szPath);
   pe->nOrdinal = -1;
   pe->nPermille = 0;
   int yDoc = (int) (pv->dYTarget + 0.5) - pv->cyTop;
   if (yDoc > 0)
      MdLayout_GetAnchor(&pv->lay, yDoc, &pe->nOrdinal, &pe->nPermille);
}


static void View_PushEntry(PVIEW pv, PVIEWPLACE a, int* pc) {

   if (*pc == MAX_HISTORY) {
      MoveMemory(a, a + 1, sizeof(VIEWPLACE) * (MAX_HISTORY - 1));
      (*pc)--;
   }
   View_SaveEntry(pv, &a[(*pc)++]);
}


BOOL View_HasHistory(PVIEW pv, BOOL fBack) {

   return((fBack ? pv->cBack : pv->cFwd) > 0);
}


void View_GoHistory(PVIEW pv, BOOL fBack) {

   PVIEWPLACE aFrom = fBack ? pv->aBack : pv->aFwd;
   int* pcFrom = fBack ? &pv->cBack : &pv->cFwd;
   PVIEWPLACE aTo = fBack ? pv->aFwd : pv->aBack;
   int* pcTo = fBack ? &pv->cFwd : &pv->cBack;
   if (*pcFrom == 0)
      return;

   VIEWPLACE e = aFrom[--(*pcFrom)];
   View_PushEntry(pv, aTo, pcTo);
   BOOL fSame = (lstrcmpiW(e.szPath, pv->szPath) == 0);
   if (!fSame) {
      int cBack = pv->cBack, cFwd = pv->cFwd;
      View_Load(pv, e.szPath);
      pv->cBack = cBack;
      pv->cFwd = cFwd;
   }
   double y = 0;
   if (e.nOrdinal >= 0)
      y = MdLayout_AnchorY(&pv->lay, e.nOrdinal, e.nPermille) + pv->cyTop;
   View_ScrollTo(pv, y, fSame);
   Frame_OnViewChanged(pv);
}


static BOOL View_GoToSlug(PVIEW pv, PCWSTR pszSlug, BOOL fSmooth) {

   WCHAR sz[256];
   if (pv->pdoc == NULL || pszSlug == NULL || *pszSlug == 0)
      return(FALSE);
   StringCchCopyW(sz, chDIMOF(sz), pszSlug);
   UrlUnescapeW(sz, NULL, NULL, URL_UNESCAPE_INPLACE);
   int nOrdinal = MdDoc_FindHeading(pv->pdoc, sz);
   if (nOrdinal < 0)
      return(FALSE);
   View_ScrollTo(pv, MdLayout_AnchorY(&pv->lay, nOrdinal, 0) + pv->cyTop -
      Em(pv, 1.0), fSmooth);
   return(TRUE);
}


void View_Open(PVIEW pv, PCWSTR pszPath, PCWSTR pszFragment, BOOL fHistory) {

   WCHAR szFull[MAX_PATH];
   if (GetFullPathNameW(pszPath, chDIMOF(szFull), szFull, NULL) == 0)
      StringCchCopyW(szFull, chDIMOF(szFull), pszPath);

   if (fHistory) {
      View_PushEntry(pv, pv->aBack, &pv->cBack);
      pv->cFwd = 0;
   }
   if (lstrcmpiW(szFull, pv->szPath) != 0 || !pv->fFileOk) {
      int cBack = pv->cBack, cFwd = pv->cFwd;
      View_Load(pv, szFull);
      pv->cBack = cBack;
      pv->cFwd = cFwd;
      View_GoToSlug(pv, pszFragment, FALSE);
   } else {
      View_GoToSlug(pv, pszFragment, TRUE);
   }
   Frame_OnViewChanged(pv);
}


static BOOL IsMarkdownFile(PCWSTR pszPath) {

   static const PCWSTR s_apsz[] = {
      L".md", L".markdown", L".mdown", L".mkd", L".mkdn"
   };
   PCWSTR pszExt = PathFindExtensionW(pszPath);
   for (int i = 0; i < chDIMOF(s_apsz); i++) {
      if (lstrcmpiW(pszExt, s_apsz[i]) == 0)
         return(TRUE);
   }
   return(FALSE);
}


// "/docs/x.md" in a repository means the repository root
static void LinkRoot(PCWSTR pszBaseDir, PWSTR pszRoot, int cchRoot) {

   WCHAR sz[MAX_PATH], szGit[MAX_PATH];
   StringCchCopyW(sz, chDIMOF(sz), pszBaseDir);
   do {
      if (PathCombineW(szGit, sz, L".git") != NULL &&
         GetFileAttributesW(szGit) != INVALID_FILE_ATTRIBUTES) {
         StringCchCopyW(pszRoot, cchRoot, sz);
         return;
      }
   } while (PathRemoveFileSpecW(sz) && sz[0] != 0);
   StringCchCopyW(pszRoot, cchRoot, pszBaseDir);
}


static void View_OpenLocal(PVIEW pv, PCWSTR pszPath, PCWSTR pszFragment,
   int nOpen) {

   DWORD dwAttr = GetFileAttributesW(pszPath);
   if (dwAttr == INVALID_FILE_ATTRIBUTES) {
      MessageBeep(MB_ICONWARNING);
   } else if (dwAttr & FILE_ATTRIBUTE_DIRECTORY) {
      ShellExecuteW(FrameOf(pv), NULL, pszPath, NULL, NULL, SW_SHOWNORMAL);
   } else if (IsMarkdownFile(pszPath)) {
      if (nOpen == OPEN_TAB)
         Frame_OpenTab(pv, pszPath, pszFragment);
      else if (nOpen == OPEN_WINDOW)
         Frame_OpenWindow(pv, pszPath, pszFragment);
      else
         View_Open(pv, pszPath, pszFragment, TRUE);
   } else if (AssocIsDangerous(pszPath)) {
      // Never run programs from a document: show them in Explorer instead
      PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(pszPath);
      if (pidl != NULL) {
         SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
         ILFree(pidl);
      }
   } else {
      ShellExecuteW(FrameOf(pv), NULL, pszPath, NULL, NULL, SW_SHOWNORMAL);
   }
}


// Asks whether a recent file that no longer exists leaves the list
static BOOL AskRemoveRecent(HWND hwnd, PCWSTR pszPath) {

   BOOL fIt = IsItalian();
   const TASKDIALOG_BUTTON abtn[] = {
      { IDYES, fIt ? L"Rimuovi" : L"Remove" },
      { IDNO,  fIt ? L"Mantieni" : L"Keep" }
   };
   WCHAR szContent[MAX_PATH + 128];
   StringCchPrintfW(szContent, chDIMOF(szContent), fIt ?
      L"%s\n\nRimuoverlo dai file recenti?" :
      L"%s\n\nRemove it from the recent files?", pszPath);

   TASKDIALOGCONFIG tdc = { sizeof(tdc) };
   tdc.hwndParent = hwnd;
   tdc.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
   tdc.pszWindowTitle = APP_NAME;
   tdc.pszMainIcon = TD_WARNING_ICON;
   tdc.pszMainInstruction = fIt ? L"Questo file non esiste pi\x00F9" :
      L"This file no longer exists";
   tdc.pszContent = szContent;
   tdc.pButtons = abtn;
   tdc.cButtons = (UINT) chDIMOF(abtn);
   tdc.nDefaultButton = IDYES;
   int nButton = IDNO;
   if (FAILED(TaskDialogIndirect(&tdc, &nButton, NULL, NULL)))
      nButton = IDNO;
   return(nButton == IDYES);
}


// A file of the welcome page's "Recent files": as any other link, but offers
// to forget a file that is gone
static void View_OpenRecent(PVIEW pv, PCWSTR pszUrl, int nOpen) {

   WCHAR szPath[MAX_PATH];             // pszUrl goes with the page
   StringCchCopyW(szPath, chDIMOF(szPath), pszUrl);
   if (GetFileAttributesW(szPath) == INVALID_FILE_ATTRIBUTES) {
      if (AskRemoveRecent(FrameOf(pv), szPath)) {
         Recent_Remove(szPath);
         View_Reload(pv);              // the welcome page without it
      }
   } else if (nOpen == OPEN_WINDOW) {
      Frame_OpenWindow(pv, szPath, NULL);
   } else if (nOpen == OPEN_TAB) {
      Frame_OpenTab(pv, szPath, NULL);
   } else {
      View_Open(pv, szPath, NULL, TRUE);
   }
}


static BOOL IsFullPath(PCWSTR psz) {

   return((psz[0] != 0 && psz[1] == L':' && psz[2] == L'\\') ||
      (psz[0] == L'\\' && psz[1] == L'\\'));
}


static void View_FollowLink(PVIEW pv, int iLink, int nOpen) {

   PCWSTR pszUrl = MdDoc_LinkUrl(pv->pdoc, iLink);
   if (pszUrl == NULL || *pszUrl == 0)
      return;

   if (pv->szPath[0] == 0 && IsFullPath(pszUrl)) {
      View_OpenRecent(pv, pszUrl, nOpen);   // only the welcome page links
      return;                               //   full paths
   }

   if (pszUrl[0] == L'#') {
      if (nOpen == OPEN_TAB) {
         Frame_OpenTab(pv, pv->szPath, pszUrl + 1);
         return;
      }
      if (nOpen == OPEN_WINDOW) {
         Frame_OpenWindow(pv, pv->szPath, pszUrl + 1);
         return;
      }
      View_PushEntry(pv, pv->aBack, &pv->cBack);
      if (View_GoToSlug(pv, pszUrl + 1, TRUE))
         pv->cFwd = 0;
      else
         pv->cBack--;
      Frame_OnViewChanged(pv);
      return;
   }

   int i = 0;
   while (pszUrl[i] != 0 && (IsCharAlphaNumericW(pszUrl[i]) ||
      pszUrl[i] == L'+' || pszUrl[i] == L'-' || pszUrl[i] == L'.'))
      i++;
   if (pszUrl[i] == L':' && i >= 2) {          // a scheme, not a drive
      if (StrCmpNIW(pszUrl, L"http:", 5) == 0 ||
         StrCmpNIW(pszUrl, L"https:", 6) == 0 ||
         StrCmpNIW(pszUrl, L"mailto:", 7) == 0 ||
         (pv->szPath[0] == 0 &&     // only the built-in welcome page
            lstrcmpiW(pszUrl, L"ms-settings:defaultapps") == 0)) {
         ShellExecuteW(FrameOf(pv), NULL, pszUrl, NULL, NULL, SW_SHOWNORMAL);
      } else if (StrCmpNIW(pszUrl, L"file:", 5) == 0) {
         WCHAR szPath[MAX_PATH];
         DWORD cch = chDIMOF(szPath);
         if (SUCCEEDED(PathCreateFromUrlW(pszUrl, szPath, &cch, 0)))
            View_OpenLocal(pv, szPath, NULL, nOpen);
      } else {
         MessageBeep(MB_ICONWARNING);
      }
      return;
   }

   // A relative or absolute local path with an optional #fragment
   WCHAR sz[MAX_PATH * 2], szBase[MAX_PATH], szPath[MAX_PATH];
   StringCchCopyW(sz, chDIMOF(sz), pszUrl);
   PWSTR pszFragment = wcschr(sz, L'#');
   if (pszFragment != NULL)
      *pszFragment++ = 0;
   PWSTR pszQuery = wcschr(sz, L'?');
   if (pszQuery != NULL)
      *pszQuery = 0;
   UrlUnescapeW(sz, NULL, NULL, URL_UNESCAPE_INPLACE);
   for (PWSTR p = sz; *p != 0; p++) {
      if (*p == L'/')
         *p = L'\\';
   }
   PCWSTR pszRel = sz;
   if (sz[0] == L'\\' && sz[1] != L'\\') {
      LinkRoot(pv->pdoc->szBaseDir, szBase, chDIMOF(szBase));
      while (*pszRel == L'\\')
         pszRel++;
   } else {
      StringCchCopyW(szBase, chDIMOF(szBase), pv->pdoc->szBaseDir);
   }
   if (PathIsRelativeW(pszRel) || pszRel != sz) {
      if (PathCombineW(szPath, szBase, pszRel) == NULL)
         return;
   } else {
      StringCchCopyW(szPath, chDIMOF(szPath), pszRel);
   }
   View_OpenLocal(pv, szPath, pszFragment, nOpen);
}


///////////////////////////////////////////////////////////////////////////////
// Overlays


static void View_ThumbGeometry(PVIEW pv, int* pyTrack, int* pcyTrack,
   int* pcyThumb) {

   int cyDoc = pv->lay.cy + pv->cyTop + pv->cyBottom;
   *pyTrack = Dpi(pv, 3);
   *pcyTrack = pv->cyClient - 2 * Dpi(pv, 3);
   *pcyThumb = chMAX(Dpi(pv, 36), MulDiv(*pcyTrack, pv->cyClient,
      chMAX(cyDoc, 1)));
   *pcyThumb = chMIN(*pcyThumb, *pcyTrack);
}


static BOOL View_ThumbRect(PVIEW pv, RECT* prc) {

   int nMax = ScrollMax(pv), yTrack, cyTrack, cyThumb;
   if (nMax <= 0)
      return(FALSE);
   View_ThumbGeometry(pv, &yTrack, &cyTrack, &cyThumb);
   int y = yTrack + (int) ((cyTrack - cyThumb) * (pv->dY / nMax) + 0.5);
   int cx = pv->fThumbHot || pv->fThumbDrag ? Dpi(pv, 8) : Dpi(pv, 5);
   prc->right = pv->cxClient - Dpi(pv, 3);
   prc->left = prc->right - cx;
   prc->top = y;
   prc->bottom = y + cyThumb;
   return(TRUE);
}


static BOOL View_InThumbZone(PVIEW pv, int x) {

   return(ScrollMax(pv) > 0 && x >= pv->cxClient - Dpi(pv, 16));
}


static void View_PaintOverlays(PVIEW pv, HDC hdc) {

   RECT rc;
   if (pv->dThumbAlpha > 0.01 && View_ThumbRect(pv, &rc)) {
      double dMax = (pv->fThumbHot || pv->fThumbDrag) ? 220 : 150;
      Gfx_BlendRoundRect(hdc, &rc, (rc.right - rc.left) / 2,
         pv->ctx.acr[MDC_THUMB], (BYTE) (pv->dThumbAlpha * dMax), NULL, NULL,
         0);
   }

   if (pv->dPillAlpha > 0.01 && pv->szPill[0] != 0) {
      SIZE size;
      HGDIOBJ hfontOld = SelectObject(hdc, pv->hfontUi);
      GetTextExtentPoint32W(hdc, pv->szPill, lstrlenW(pv->szPill), &size);
      SelectObject(hdc, hfontOld);
      int cx = size.cx + Dpi(pv, 28), cy = size.cy + Dpi(pv, 12);
      rc.left = (pv->cxClient - cx) / 2;
      rc.top = pv->cyClient - cy - Dpi(pv, 28);
      rc.right = rc.left + cx;
      rc.bottom = rc.top + cy;
      Gfx_BlendRoundRect(hdc, &rc, cy / 2, pv->ctx.acr[MDC_TEXT],
         (BYTE) (pv->dPillAlpha * 225), pv->szPill, pv->hfontUi,
         pv->ctx.acr[MDC_BG]);
   }
}


///////////////////////////////////////////////////////////////////////////////
// Selection


static BOOL View_HitPos(PVIEW pv, int x, int y, PMDPOS ppos) {

   if (pv->lay.pItems == NULL)
      return(FALSE);
   return(MdLayout_HitPos(&pv->lay, &pv->ctx, DocX(pv, x), DocY(pv, y), ppos));
}


// The unit of selection mode nMode around ppos: 1 the position itself,
// 2 the word, 3 the paragraph (or table cell), 4 the whole table (outside
// tables: the paragraph)
static void View_UnitRange(PVIEW pv, int nMode, const MDPOS* ppos,
   PMDPOS pStart, PMDPOS pEnd) {

   *pStart = *pEnd = *ppos;
   if (nMode == 2)
      MdDoc_WordRange(pv->pdoc, ppos, pStart, pEnd);
   else if (nMode >= 3 &&
      !(nMode == 4 && MdDoc_TableRange(pv->pdoc, ppos, pStart, pEnd)))
      MdDoc_BlockRange(pv->pdoc, ppos, pStart, pEnd);
}


static void View_ExtendSelection(PVIEW pv, const MDPOS* ppos) {

   MDPOS s = *ppos, e = *ppos;
   View_UnitRange(pv, pv->nSelMode, ppos, &s, &e);

   if (MdPos_Compare(&s, &pv->posAnchor0) < 0) {
      pv->selStart = s;
      pv->selEnd = pv->posAnchor1;
   } else {
      pv->selStart = pv->posAnchor0;
      pv->selEnd = (MdPos_Compare(&e, &pv->posAnchor1) > 0) ? e :
         pv->posAnchor1;
   }
   Invalidate(pv);
}


static void View_ClearSelection(PVIEW pv) {

   pv->selEnd = pv->selStart;
   pv->fHasAnchor = FALSE;
   Invalidate(pv);
}


static void View_SelectAll(PVIEW pv) {

   if (pv->pdoc == NULL)
      return;
   MdDoc_AllRange(pv->pdoc, &pv->selStart, &pv->selEnd);
   pv->posAnchor0 = pv->posAnchor1 = pv->selStart;
   pv->fHasAnchor = TRUE;
   Invalidate(pv);
}


static void View_Copy(PVIEW pv, BOOL fMarkdownSource) {

   if (!HasSelection(pv) || pv->pdoc == NULL)
      return;
   if (MdExport_ToClipboard(pv->hwnd, pv->pdoc, &pv->selStart, &pv->selEnd,
      fMarkdownSource))
      View_ShowPill(pv, fMarkdownSource ? L"Markdown copied" : L"Copied");
}


// Copy (menu, Ctrl+C, Ctrl+Shift+C): the selection, or the whole document
// when nothing is selected
static void View_CopyOrAll(PVIEW pv, BOOL fMarkdownSource) {

   if (pv->pdoc == NULL)
      return;
   if (HasSelection(pv)) {
      View_Copy(pv, fMarkdownSource);
      return;
   }
   MDPOS posStart, posEnd;
   MdDoc_AllRange(pv->pdoc, &posStart, &posEnd);
   if (MdExport_ToClipboard(pv->hwnd, pv->pdoc, &posStart, &posEnd,
      fMarkdownSource))
      View_ShowPill(pv, fMarkdownSource ? L"Document Markdown copied" :
         L"Document copied");
}


// Auto-scroll while dragging a selection above or below the window
static void View_DragScroll(PVIEW pv) {

   if (!pv->fSelecting) {
      KillTimer(pv->hwnd, TIMER_DRAG);
      return;
   }
   POINT pt;
   GetCursorPos(&pt);
   ScreenToClient(pv->hwnd, &pt);
   int dy = 0;
   if (pt.y < 0)
      dy = pt.y;
   else if (pt.y >= pv->cyClient)
      dy = pt.y - pv->cyClient + 1;
   if (dy == 0)
      return;

   double dStep = chCLAMP(dy * 0.5, -(double) pv->cyClient / 2,
      (double) pv->cyClient / 2);
   View_ScrollTo(pv, pv->dY + dStep, FALSE);
   MDPOS pos;
   if (View_HitPos(pv, pt.x, chCLAMP(pt.y, 0, pv->cyClient - 1), &pos))
      View_ExtendSelection(pv, &pos);
}


///////////////////////////////////////////////////////////////////////////////
// Find


// Scrolls the current match into view (centered) when it is hidden, also
// behind the find bar
static void View_FindReveal(PVIEW pv) {

   RECT rc;
   if (pv->iFindCurrent < 0 || pv->lay.pItems == NULL ||
      !MdLayout_RangeRect(&pv->lay, &pv->ctx, &pv->pFind[pv->iFindCurrent],
      &rc))
      return;
   double yTop = rc.top + pv->cyTop - pv->dYTarget;
   double yBottom = rc.bottom + pv->cyTop - pv->dYTarget;
   if (yTop < FindBar_Bottom(&pv->fb) + Dpi(pv, 8) ||
      yBottom > pv->cyClient - Dpi(pv, 16))
      View_ScrollTo(pv, rc.top + pv->cyTop -
         (pv->cyClient - (rc.bottom - rc.top)) / 2.0, TRUE);
}


static void View_FindSetCurrent(PVIEW pv, int k) {

   pv->iFindCurrent = k;
   pv->posFind = pv->pFind[k].posStart;
   pv->fFindHasPos = TRUE;
}


// Searches the query again. The current match becomes the first one from
// the current match (so typing refines it) or, with fRestart, from the top
// of the view.
static void View_FindRun(PVIEW pv, BOOL fRestart, BOOL fScroll) {

   WCHAR szQuery[256];
   FindBar_GetQuery(&pv->fb, szQuery, chDIMOF(szQuery));
   if (pv->pFind != NULL)
      HeapFree(GetProcessHeap(), 0, pv->pFind);
   pv->pFind = NULL;
   pv->cFind = 0;
   pv->iFindCurrent = -1;

   if (!FindBar_IsVisible(&pv->fb) || szQuery[0] == 0)
      pv->fFindHasPos = FALSE;
   else if (pv->pdoc != NULL)
      pv->cFind = MdDoc_Find(pv->pdoc, szQuery, &pv->pFind);

   if (pv->cFind > 0) {
      MDPOS posFrom;
      BOOL fFrom = !fRestart && pv->fFindHasPos;
      if (fFrom)
         posFrom = pv->posFind;
      else
         fFrom = View_HitPos(pv, pv->xContent, 0, &posFrom);
      int lo = 0, hi = pv->cFind;
      while (fFrom && lo < hi) {
         int mid = (lo + hi) / 2;
         if (MdPos_Compare(&pv->pFind[mid].posStart, &posFrom) < 0)
            lo = mid + 1;
         else
            hi = mid;
      }
      View_FindSetCurrent(pv, (lo < pv->cFind) ? lo : 0);
      if (fScroll)
         View_FindReveal(pv);
   }
   FindBar_SetResult(&pv->fb, pv->iFindCurrent, pv->cFind);
   Invalidate(pv);
}


static void View_FindOpen(PVIEW pv) {

   BOOL fWasVisible = FindBar_IsVisible(&pv->fb);
   FindBar_Show(&pv->fb);
   if (!fWasVisible)
      View_FindRun(pv, TRUE, TRUE);
}


static void View_FindClose(PVIEW pv) {

   FindBar_Hide(&pv->fb);
   View_FindRun(pv, FALSE, FALSE);          // drops the matches
   SetFocus(pv->hwnd);
}


static void View_FindStep(PVIEW pv, int nDir) {

   if (!FindBar_IsVisible(&pv->fb)) {
      View_FindOpen(pv);
      return;
   }
   if (pv->cFind == 0)
      return;
   View_FindSetCurrent(pv, (pv->iFindCurrent + nDir + pv->cFind) % pv->cFind);
   View_FindReveal(pv);
   FindBar_SetResult(&pv->fb, pv->iFindCurrent, pv->cFind);
   Invalidate(pv);
}


///////////////////////////////////////////////////////////////////////////////
// Message handlers


static BOOL View_OnCreate(HWND hwnd, LPCREATESTRUCT pcs) {

   UNREFERENCED_PARAMETER(pcs);
   PVIEW pv = GetView(hwnd);
   pv->nDpi = GetDpiForWindow(hwnd);
   pv->iHoverLink = pv->iDownLink = pv->iMiddleLink = -1;
   pv->iFindCurrent = -1;
   QueryPerformanceFrequency(&pv->liFreq);

   MdCtx_Init(&pv->ctx);
   MdCtx_SetScale(&pv->ctx, ZoomScale(pv));
   MdCtx_SetTheme(&pv->ctx, Frame_IsDark());
   View_CreateUiFont(pv);
   FindBar_Create(&pv->fb, hwnd);
   DragAcceptFiles(hwnd, TRUE);
   return(TRUE);
}


static void View_FreeBackBuffer(PVIEW pv) {

   if (pv->hdcBack != NULL) {
      SelectObject(pv->hdcBack, pv->hbmBackOld);
      DeleteObject(pv->hbmBack);
      DeleteDC(pv->hdcBack);
   }
   pv->hdcBack = NULL;
   pv->hbmBack = NULL;
   pv->cxBack = pv->cyBack = 0;
}


static void View_OnDestroy(HWND hwnd) {

   PVIEW pv = GetView(hwnd);
   KillTimer(hwnd, TIMER_ANIM);
   KillTimer(hwnd, TIMER_WATCH);
   KillTimer(hwnd, TIMER_DRAG);
   MdLayout_Free(&pv->lay);
   MdDoc_Destroy(pv->pdoc);
   pv->pdoc = NULL;
   if (pv->pFind != NULL)
      HeapFree(GetProcessHeap(), 0, pv->pFind);
   pv->pFind = NULL;
   pv->cFind = 0;
   FindBar_Destroy(&pv->fb);
   MdCtx_Destroy(&pv->ctx);
   View_FreeBackBuffer(pv);
   if (pv->hfontUi != NULL)
      DeleteObject(pv->hfontUi);
   pv->hfontUi = NULL;
}


// Lays the document out again if the window, the zoom or the DPI changed
static void View_UpdateLayout(PVIEW pv) {

   View_Metrics(pv);
   int xMin, xMax;
   View_LayoutRoom(pv, &xMin, &xMax);
   if (pv->lay.pItems == NULL || pv->lay.cx != pv->cxContent ||
      pv->dLayoutScale != pv->ctx.dScale ||
      (pv->lay.fWide && (pv->lay.xMin != xMin || pv->lay.xMax != xMax))) {
      View_Relayout(pv, 0);
   } else {
      pv->dY = pv->dYTarget = chCLAMP(pv->dYTarget, 0.0,
         (double) ScrollMax(pv));
      Invalidate(pv);
   }
}


static void View_OnSize(HWND hwnd, UINT state, int cx, int cy) {

   UNREFERENCED_PARAMETER(state);
   PVIEW pv = GetView(hwnd);
   if (cx <= 0 || cy <= 0)
      return;
   pv->cxClient = cx;
   pv->cyClient = cy;
   FindBar_Layout(&pv->fb, cx, pv->nDpi);
   View_UpdateLayout(pv);
}


static BOOL View_OnEraseBkgnd(HWND hwnd, HDC hdc) {

   UNREFERENCED_PARAMETER(hwnd);
   UNREFERENCED_PARAMETER(hdc);
   return(TRUE);                       // everything is painted in WM_PAINT
}


static BOOL View_EnsureBackBuffer(PVIEW pv, HDC hdc) {

   if (pv->hdcBack != NULL && pv->cxBack >= pv->cxClient &&
      pv->cyBack >= pv->cyClient)
      return(TRUE);
   int cx = chMAX(pv->cxClient, pv->cxBack);
   int cy = chMAX(pv->cyClient, pv->cyBack);
   View_FreeBackBuffer(pv);
   pv->hdcBack = CreateCompatibleDC(hdc);
   pv->hbmBack = CreateCompatibleBitmap(hdc, cx, cy);
   if (pv->hdcBack == NULL || pv->hbmBack == NULL) {
      if (pv->hbmBack != NULL) DeleteObject(pv->hbmBack);
      if (pv->hdcBack != NULL) DeleteDC(pv->hdcBack);
      pv->hdcBack = NULL;
      pv->hbmBack = NULL;
      return(FALSE);
   }
   pv->cxBack = cx;
   pv->cyBack = cy;
   pv->hbmBackOld = SelectObject(pv->hdcBack, pv->hbmBack);
   return(TRUE);
}


static void View_OnPaint(HWND hwnd) {

   PVIEW pv = GetView(hwnd);
   PAINTSTRUCT ps;
   HDC hdc = BeginPaint(hwnd, &ps);
   if (pv->cxClient > 0 && pv->cyClient > 0 && View_EnsureBackBuffer(pv, hdc)) {
      HDC hdcB = pv->hdcBack;
      RECT rc = { 0, 0, pv->cxClient, pv->cyClient };
      SetDCBrushColor(hdcB, pv->ctx.acr[MDC_BG]);
      FillRect(hdcB, &rc, (HBRUSH) GetStockObject(DC_BRUSH));

      if (pv->pdoc != NULL && pv->lay.pItems != NULL) {
         int y = ScrollY(pv);
         BOOL fSel = HasSelection(pv);
         MDHILITE hl = { pv->pFind, pv->cFind, pv->iFindCurrent };
         MdPaint(hdcB, &pv->lay, pv->pdoc, &pv->ctx, pv->xContent,
            pv->cyTop - y, y - pv->cyTop, y - pv->cyTop + pv->cyClient,
            pv->iHoverLink, fSel ? &pv->selStart : NULL,
            fSel ? &pv->selEnd : NULL, &hl);
      }
      View_PaintOverlays(pv, hdcB);
      FindBar_Paint(&pv->fb, hdcB, &pv->ctx);
      BitBlt(hdc, ps.rcPaint.left, ps.rcPaint.top,
         ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
         hdcB, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
   }
   EndPaint(hwnd, &ps);
}


static void View_OnTimer(HWND hwnd, UINT id) {

   PVIEW pv = GetView(hwnd);
   switch (id) {
   case TIMER_ANIM:  View_Animate(pv);    break;
   case TIMER_WATCH: View_CheckFile(pv);  break;
   case TIMER_DRAG:  View_DragScroll(pv); break;
   }
}


static void View_OnMouseWheel(HWND hwnd, int xPos, int yPos, int zDelta,
   UINT fwKeys) {

   PVIEW pv = GetView(hwnd);
   if (fwKeys & MK_CONTROL) {
      POINT pt = { xPos, yPos };
      ScreenToClient(hwnd, &pt);
      pv->nZoomAccum += zDelta;
      int nSteps = pv->nZoomAccum / WHEEL_DELTA;
      if (nSteps != 0) {
         pv->nZoomAccum -= nSteps * WHEEL_DELTA;
         View_SetZoom(pv, pv->iZoom + nSteps, chCLAMP(pt.y, 0, pv->cyClient));
      }
      return;
   }
   pv->nZoomAccum = 0;

   UINT uLines = 3;
   SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &uLines, 0);
   double dSteps = -(double) zDelta / WHEEL_DELTA;
   if (uLines == WHEEL_PAGESCROLL)
      View_ScrollBy(pv, dSteps * PageStep(pv));
   else
      View_ScrollBy(pv, dSteps * uLines * LineStep(pv));
}


static void View_UpdateHover(PVIEW pv, int x, int y) {

   int iLink = -1;
   BOOL fHot = pv->fThumbDrag;
   if (x >= 0 && y >= 0 && x < pv->cxClient && y < pv->cyClient &&
      !FindBar_HitTest(&pv->fb, x, y)) {
      if (View_InThumbZone(pv, x))
         fHot = TRUE;
      else if (!pv->fSelecting && pv->lay.pItems != NULL)
         iLink = MdLayout_HitLink(&pv->lay, DocX(pv, x), DocY(pv, y));
   }
   if (iLink != pv->iHoverLink) {
      pv->iHoverLink = iLink;
      Invalidate(pv);
   }
   if (fHot != pv->fThumbHot) {
      pv->fThumbHot = fHot;
      View_StartAnim(pv);
      Invalidate(pv);
   }
}


static void View_DragThumb(PVIEW pv, int y) {

   int nMax = ScrollMax(pv), yTrack, cyTrack, cyThumb;
   if (nMax <= 0)
      return;
   View_ThumbGeometry(pv, &yTrack, &cyTrack, &cyThumb);
   double d = (double) (y - pv->dyThumbGrab - yTrack) /
      chMAX(1, cyTrack - cyThumb);
   View_ScrollTo(pv, d * nMax, FALSE);
}


static void View_OnMouseMove(HWND hwnd, int x, int y, UINT keyFlags) {

   PVIEW pv = GetView(hwnd);
   UNREFERENCED_PARAMETER(keyFlags);
   if (!pv->fTrackLeave) {
      TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
      TrackMouseEvent(&tme);
      pv->fTrackLeave = TRUE;
   }
   if (pv->fThumbDrag) {
      View_DragThumb(pv, y);
      return;
   }
   if (pv->fSelecting) {
      if (abs(x - pv->ptDown.x) > GetSystemMetrics(SM_CXDRAG) ||
         abs(y - pv->ptDown.y) > GetSystemMetrics(SM_CYDRAG))
         pv->iDownLink = -1;           // a drag, not a link click
      MDPOS pos;
      if (View_HitPos(pv, x, chCLAMP(y, 0, pv->cyClient - 1), &pos))
         View_ExtendSelection(pv, &pos);
      return;
   }
   if (FindBar_OnMouseMove(&pv->fb, x, y)) {
      View_UpdateHover(pv, -1, -1);
      return;
   }
   View_UpdateHover(pv, x, y);
}


static void View_OnLButtonDown(HWND hwnd, BOOL fDoubleClick, int x, int y,
   UINT keyFlags) {

   PVIEW pv = GetView(hwnd);
   UNREFERENCED_PARAMETER(fDoubleClick);
   if (FindBar_OnLButtonDown(&pv->fb, x, y))
      return;
   SetFocus(hwnd);

   if (View_InThumbZone(pv, x)) {
      RECT rc;
      View_ThumbRect(pv, &rc);
      if (y < rc.top || y >= rc.bottom) {
         pv->dyThumbGrab = (rc.bottom - rc.top) / 2;
         View_DragThumb(pv, y);
      } else {
         pv->dyThumbGrab = y - rc.top;
      }
      pv->fThumbDrag = TRUE;
      SetCapture(hwnd);
      View_StartAnim(pv);
      return;
   }

   // Click counting: 1 = characters, 2 = word, 3 = paragraph (or table
   // cell), 4 = table
   DWORD dwNow = (DWORD) GetMessageTime();
   if (dwNow - pv->dwLastClick <= GetDoubleClickTime() &&
      abs(x - pv->ptLastClick.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
      abs(y - pv->ptLastClick.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2)
      pv->cClicks = pv->cClicks % 4 + 1;
   else
      pv->cClicks = 1;
   pv->dwLastClick = dwNow;
   pv->ptLastClick.x = x;
   pv->ptLastClick.y = y;
   pv->ptDown = pv->ptLastClick;

   BOOL fShift = (keyFlags & MK_SHIFT) && pv->fHasAnchor;
   pv->iDownLink = -1;
   if (pv->cClicks == 1 && pv->lay.pItems != NULL)
      pv->iDownLink = MdLayout_HitLink(&pv->lay, DocX(pv, x), DocY(pv, y));

   MDPOS pos;
   if (!View_HitPos(pv, x, y, &pos))
      return;
   if (fShift) {
      pv->nSelMode = 1;
      if (pv->iDownLink < 0)           // a link: only if the mouse moves
         View_ExtendSelection(pv, &pos);
   } else {
      pv->nSelMode = pv->cClicks;
      View_UnitRange(pv, pv->nSelMode, &pos, &pv->posAnchor0, &pv->posAnchor1);
      pv->selStart = pv->posAnchor0;
      pv->selEnd = pv->posAnchor1;
      pv->fHasAnchor = TRUE;
   }
   pv->fSelecting = TRUE;
   SetCapture(hwnd);
   SetTimer(hwnd, TIMER_DRAG, 30, NULL);
   if (pv->iHoverLink >= 0) {
      pv->iHoverLink = -1;
   }
   Invalidate(pv);
}


static void View_OnLButtonUp(HWND hwnd, int x, int y, UINT keyFlags) {

   PVIEW pv = GetView(hwnd);
   if (FindBar_OnLButtonUp(&pv->fb, x, y))
      return;
   if (pv->fThumbDrag) {
      pv->fThumbDrag = FALSE;
      ReleaseCapture();
      View_ShowThumb(pv);
      View_UpdateHover(pv, x, y);
      return;
   }
   if (!pv->fSelecting)
      return;

   pv->fSelecting = FALSE;
   KillTimer(hwnd, TIMER_DRAG);
   ReleaseCapture();
   int iLink = pv->iDownLink;
   pv->iDownLink = -1;
   if (iLink >= 0 && pv->lay.pItems != NULL &&
      MdLayout_HitLink(&pv->lay, DocX(pv, x), DocY(pv, y)) == iLink) {
      View_ClearSelection(pv);
      View_FollowLink(pv, iLink, (keyFlags & MK_CONTROL) ? OPEN_TAB :
         (keyFlags & MK_SHIFT) ? OPEN_WINDOW : OPEN_HERE);
   }
   View_UpdateHover(pv, x, y);
}


// Middle button: the link opens in a new tab
static void View_OnMButton(PVIEW pv, int x, int y, BOOL fDown) {

   int iLink = -1;
   if (pv->lay.pItems != NULL && !View_InThumbZone(pv, x) &&
      !FindBar_HitTest(&pv->fb, x, y))
      iLink = MdLayout_HitLink(&pv->lay, DocX(pv, x), DocY(pv, y));
   if (fDown) {
      pv->iMiddleLink = iLink;
   } else {
      if (iLink >= 0 && iLink == pv->iMiddleLink)
         View_FollowLink(pv, iLink, OPEN_TAB);
      pv->iMiddleLink = -1;
   }
}


static void View_OnCaptureChanged(PVIEW pv) {

   if (pv->fSelecting) {
      pv->fSelecting = FALSE;
      KillTimer(pv->hwnd, TIMER_DRAG);
   }
   pv->fThumbDrag = FALSE;
}


static BOOL View_OnSetCursor(HWND hwnd, HWND hwndCursor, UINT codeHitTest,
   UINT msg) {

   PVIEW pv = GetView(hwnd);
   if (codeHitTest != HTCLIENT)
      return(FORWARD_WM_SETCURSOR(hwnd, hwndCursor, codeHitTest, msg,
         DefWindowProcW));
   if (hwndCursor != hwnd)
      return(FALSE);                   // the find box sets its own

   POINT pt;
   GetCursorPos(&pt);
   ScreenToClient(hwnd, &pt);
   PCWSTR pszCursor = IDC_ARROW;
   if (pv->fThumbDrag || View_InThumbZone(pv, pt.x) ||
      (!pv->fSelecting && FindBar_HitTest(&pv->fb, pt.x, pt.y)))
      pszCursor = IDC_ARROW;
   else if (pv->fSelecting)
      pszCursor = IDC_IBEAM;
   else if (pv->lay.pItems != NULL &&
      MdLayout_HitLink(&pv->lay, DocX(pv, pt.x), DocY(pv, pt.y)) >= 0)
      pszCursor = IDC_HAND;
   else if (pv->lay.pItems != NULL &&
      MdLayout_IsOverText(&pv->lay, DocX(pv, pt.x), DocY(pv, pt.y)))
      pszCursor = IDC_IBEAM;
   SetCursor(LoadCursorW(NULL, pszCursor));
   return(TRUE);
}


static void View_OpenDialog(PVIEW pv) {

   WCHAR szFile[MAX_PATH] = L"";
   OPENFILENAMEW ofn = { sizeof(ofn) };
   ofn.hwndOwner = FrameOf(pv);
   ofn.lpstrFilter = L"Markdown files\0*.md;*.markdown;*.mdown;*.mkd;*.mkdn\0"
      L"All files\0*.*\0";
   ofn.lpstrFile = szFile;
   ofn.nMaxFile = chDIMOF(szFile);
   ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
   if (GetOpenFileNameW(&ofn))
      View_Open(pv, szFile, NULL, TRUE);
}


static void View_Print(PVIEW pv) {

   if (pv->pdoc == NULL || pv->fPrinting)
      return;
   pv->fPrinting = TRUE;
   Print_Show(FrameOf(pv), pv->pdoc, (pv->szPath[0] != 0) ?
      PathFindFileNameW(pv->szPath) : APP_NAME);
   pv->fPrinting = FALSE;
}


// Right button, Shift+F10 or the menu key: the keyboard commands, with their
// keys (WM_COMMAND IDM_CTX_*). FALSE: not over the document (DefWindowProc).
static BOOL View_OnContextMenu(PVIEW pv, LPARAM lParam) {

   POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
   RECT rc;
   GetClientRect(pv->hwnd, &rc);
   if (lParam == (LPARAM) -1) {           // keyboard: at the mouse, if inside
      GetCursorPos(&pt);
      ScreenToClient(pv->hwnd, &pt);
      if (!PtInRect(&rc, pt)) {
         pt.x = Em(pv, 1.0);
         pt.y = Em(pv, 1.0);
      }
      ClientToScreen(pv->hwnd, &pt);
   } else {
      POINT ptClient = pt;
      ScreenToClient(pv->hwnd, &ptClient);
      if (!PtInRect(&rc, ptClient))
         return(FALSE);
      if (FindBar_HitTest(&pv->fb, ptClient.x, ptClient.y))
         return(TRUE);
   }

   BOOL fIt = IsItalian();
   UINT uDoc = MF_STRING | ((pv->pdoc == NULL) ? MF_GRAYED : 0);
   int iZoomMax = (int) chDIMOF(s_anZoom) - 1;

   HMENU hmenuZoom = CreatePopupMenu();
   AppendMenuW(hmenuZoom, MF_STRING | ((pv->iZoom >= iZoomMax) ? MF_GRAYED : 0),
      IDM_CTX_ZOOMIN, fIt ? L"Aumenta\tCtrl++" : L"Increase\tCtrl++");
   AppendMenuW(hmenuZoom, MF_STRING | ((pv->iZoom <= 0) ? MF_GRAYED : 0),
      IDM_CTX_ZOOMOUT, fIt ? L"Riduci\tCtrl+-" : L"Decrease\tCtrl+-");
   AppendMenuW(hmenuZoom, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenuZoom, MF_STRING, IDM_CTX_ZOOMRESET,
      fIt ? L"Ripristina\tCtrl+0" : L"Reset\tCtrl+0");

   HMENU hmenu = CreatePopupMenu();
   AppendMenuW(hmenu, uDoc, IDM_CTX_SELECTALL,
      fIt ? L"Seleziona tutto\tCtrl+A" : L"Select All\tCtrl+A");
   AppendMenuW(hmenu, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenu, uDoc, IDM_CTX_COPY,
      fIt ? L"Copia\tCtrl+C" : L"Copy\tCtrl+C");
   AppendMenuW(hmenu, uDoc, IDM_CTX_COPYMD, fIt ?
      L"Copia Markdown\tCtrl+Maiusc+C" : L"Copy Markdown\tCtrl+Shift+C");
   AppendMenuW(hmenu, uDoc, IDM_CTX_FIND,
      fIt ? L"Trova...\tCtrl+F" : L"Find...\tCtrl+F");
   AppendMenuW(hmenu, uDoc, IDM_CTX_PRINT, Print_MenuText());
   AppendMenuW(hmenu, MF_STRING, IDM_CTX_RELOAD,
      fIt ? L"Ricarica\tF5" : L"Reload\tF5");
   AppendMenuW(hmenu, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenu, MF_POPUP, (UINT_PTR) hmenuZoom, L"Zoom");
   AppendMenuW(hmenu, MF_STRING, IDM_CTX_THEME, fIt ?
      L"Attiva/disattiva modalità scura\tCtrl+T" :
      L"Switch Dark Mode\tCtrl+T");
   UINT uAlign = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN :
      TPM_LEFTALIGN;
   TrackPopupMenuEx(hmenu, uAlign | TPM_TOPALIGN | TPM_RIGHTBUTTON, pt.x, pt.y,
      pv->hwnd, NULL);
   DestroyMenu(hmenu);                     // and its Zoom submenu
   return(TRUE);
}


static void View_OnKey(HWND hwnd, UINT vk, BOOL fDown, int cRepeat,
   UINT flags) {

   PVIEW pv = GetView(hwnd);
   UNREFERENCED_PARAMETER(fDown);
   UNREFERENCED_PARAMETER(cRepeat);
   UNREFERENCED_PARAMETER(flags);
   BOOL fCtrl = (GetKeyState(VK_CONTROL) < 0);
   BOOL fShift = (GetKeyState(VK_SHIFT) < 0);

   switch (vk) {
   case VK_UP:     View_ScrollBy(pv, -LineStep(pv) * 1.3); break;
   case VK_DOWN:   View_ScrollBy(pv, LineStep(pv) * 1.3);  break;
   case VK_PRIOR:  View_ScrollBy(pv, -PageStep(pv));       break;
   case VK_NEXT:   View_ScrollBy(pv, PageStep(pv));        break;
   case VK_SPACE:
      View_ScrollBy(pv, fShift ? -PageStep(pv) : PageStep(pv));
      break;
   case VK_HOME:   View_ScrollTo(pv, 0, TRUE);           break;
   case VK_END:    View_ScrollTo(pv, ScrollMax(pv), TRUE); break;
   case VK_BACK:   View_GoHistory(pv, TRUE);             break;
   case VK_F5:     View_Reload(pv);                    break;
   case VK_F3:     View_FindStep(pv, fShift ? -1 : 1);   break;

   case VK_ESCAPE:                     // never closes the window: Alt+F4 does
      if (FindBar_IsVisible(&pv->fb))
         View_FindClose(pv);
      else if (HasSelection(pv))
         View_ClearSelection(pv);
      break;

   case 'F':
      if (fCtrl) View_FindOpen(pv);
      break;

   case 'A':
      if (fCtrl) View_SelectAll(pv);
      break;

   case 'C':
      if (fCtrl) View_CopyOrAll(pv, fShift);
      break;

   case VK_INSERT:
      if (fCtrl) View_CopyOrAll(pv, FALSE);
      break;

   case 'O':
      if (fCtrl) View_OpenDialog(pv);
      break;

   case 'P':
      if (fCtrl) View_Print(pv);
      break;

   case 'T':
      if (fCtrl) Frame_ToggleTheme();
      break;

   case '0':
   case VK_NUMPAD0:
      if (fCtrl) View_SetZoom(pv, ZOOM_DEFAULT, 0);
      break;

   case VK_OEM_PLUS:
   case VK_ADD:
      if (fCtrl) View_SetZoom(pv, pv->iZoom + 1, 0);
      break;

   case VK_OEM_MINUS:
   case VK_SUBTRACT:
      if (fCtrl) View_SetZoom(pv, pv->iZoom - 1, 0);
      break;
   }
}


static void View_OnSysKey(HWND hwnd, UINT vk, BOOL fDown, int cRepeat,
   UINT flags) {

   PVIEW pv = GetView(hwnd);
   UNREFERENCED_PARAMETER(fDown);
   if (vk == VK_LEFT) {
      View_GoHistory(pv, TRUE);
   } else if (vk == VK_RIGHT) {
      View_GoHistory(pv, FALSE);
   } else {
      FORWARD_WM_SYSKEYDOWN(hwnd, vk, cRepeat, flags, DefWindowProcW);
   }
}


// The first file opens here, the others in new tabs
static void View_OnDropFiles(PVIEW pv, HDROP hdrop) {

   WCHAR sz[MAX_PATH];
   UINT c = DragQueryFileW(hdrop, 0xFFFFFFFF, NULL, 0);
   for (UINT i = 1; i < c; i++) {
      if (DragQueryFileW(hdrop, i, sz, chDIMOF(sz)) > 0)
         Frame_OpenTab(pv, sz, NULL);
   }
   if (DragQueryFileW(hdrop, 0, sz, chDIMOF(sz)) > 0)
      View_Open(pv, sz, NULL, TRUE);
   DragFinish(hdrop);
   SetForegroundWindow(FrameOf(pv));
}


///////////////////////////////////////////////////////////////////////////////


static LRESULT WINAPI View_WndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
   LPARAM lParam) {

   PVIEW pv = GetView(hwnd);
   if (pv == NULL) {
      if (uMsg == WM_NCCREATE) {
         PVIEW* ppv = (PVIEW*) ((LPCREATESTRUCTW) lParam)->lpCreateParams;
         pv = *ppv;
         *ppv = NULL;                  // the window owns it now
         pv->hwnd = hwnd;
         SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) pv);
      }
      return(DefWindowProcW(hwnd, uMsg, wParam, lParam));
   }

   switch (uMsg) {
      HANDLE_MSG(hwnd, WM_CREATE,        View_OnCreate);
      HANDLE_MSG(hwnd, WM_DESTROY,       View_OnDestroy);
      HANDLE_MSG(hwnd, WM_SIZE,          View_OnSize);
      HANDLE_MSG(hwnd, WM_ERASEBKGND,    View_OnEraseBkgnd);
      HANDLE_MSG(hwnd, WM_PAINT,         View_OnPaint);
      HANDLE_MSG(hwnd, WM_TIMER,         View_OnTimer);
      HANDLE_MSG(hwnd, WM_MOUSEWHEEL,    View_OnMouseWheel);
      HANDLE_MSG(hwnd, WM_MOUSEMOVE,     View_OnMouseMove);
      HANDLE_MSG(hwnd, WM_LBUTTONDOWN,   View_OnLButtonDown);
      HANDLE_MSG(hwnd, WM_LBUTTONUP,     View_OnLButtonUp);
      HANDLE_MSG(hwnd, WM_SETCURSOR,     View_OnSetCursor);
      HANDLE_MSG(hwnd, WM_KEYDOWN,       View_OnKey);
      HANDLE_MSG(hwnd, WM_SYSKEYDOWN,    View_OnSysKey);

   case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      HeapFree(GetProcessHeap(), 0, pv);
      break;

   case WM_SETFOCUS:
      pv->fb.fEditFocus = FALSE;
      return(0);

   case WM_MBUTTONDOWN:
   case WM_MBUTTONUP:
      View_OnMButton(pv, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
         uMsg == WM_MBUTTONDOWN);
      return(0);

   case WM_DROPFILES:
      View_OnDropFiles(pv, (HDROP) wParam);
      return(0);

   case WM_CAPTURECHANGED:
      View_OnCaptureChanged(pv);
      FindBar_OnCaptureLost(&pv->fb);
      return(0);

   case WM_MOUSELEAVE:
      pv->fTrackLeave = FALSE;
      View_UpdateHover(pv, -1, -1);
      FindBar_OnMouseMove(&pv->fb, -1, -1);
      return(0);

   case WM_COMMAND:
      if (LOWORD(wParam) == IDC_FINDEDIT && HIWORD(wParam) == EN_CHANGE) {
         View_FindRun(pv, FALSE, TRUE);
         return(0);
      }
      if (HIWORD(wParam) == 0 && lParam == 0) {      // context menu
         switch (LOWORD(wParam)) {
         case IDM_CTX_SELECTALL: View_SelectAll(pv);                 return(0);
         case IDM_CTX_COPY:      View_CopyOrAll(pv, FALSE);          return(0);
         case IDM_CTX_COPYMD:    View_CopyOrAll(pv, TRUE);           return(0);
         case IDM_CTX_FIND:      View_FindOpen(pv);                  return(0);
         case IDM_CTX_PRINT:     View_Print(pv);                     return(0);
         case IDM_CTX_RELOAD:    View_Reload(pv);                    return(0);
         case IDM_CTX_ZOOMIN:    View_SetZoom(pv, pv->iZoom + 1, 0); return(0);
         case IDM_CTX_ZOOMOUT:   View_SetZoom(pv, pv->iZoom - 1, 0); return(0);
         case IDM_CTX_ZOOMRESET: View_SetZoom(pv, ZOOM_DEFAULT, 0);  return(0);
         case IDM_CTX_THEME:     Frame_ToggleTheme();                return(0);
         }
      }
      break;

   case WM_CONTEXTMENU:
      if ((HWND) wParam == hwnd && View_OnContextMenu(pv, lParam))
         return(0);
      break;

   case WM_CTLCOLOREDIT:
      if ((HWND) lParam == FindBar_Edit(&pv->fb))
         return((LRESULT) FindBar_CtlColor(&pv->fb, (HDC) wParam, &pv->ctx));
      break;

   case WM_APP_FIND:
      switch (wParam) {
      case FINDCMD_NEXT:  View_FindStep(pv, 1);  break;
      case FINDCMD_PREV:  View_FindStep(pv, -1); break;
      case FINDCMD_CLOSE: View_FindClose(pv);    break;
      }
      return(0);

   case WM_APPCOMMAND:
      switch (GET_APPCOMMAND_LPARAM(lParam)) {
      case APPCOMMAND_BROWSER_BACKWARD: View_GoHistory(pv, TRUE);  return(TRUE);
      case APPCOMMAND_BROWSER_FORWARD:  View_GoHistory(pv, FALSE); return(TRUE);
      case APPCOMMAND_BROWSER_REFRESH:  View_Reload(pv);           return(TRUE);
      }
      break;
   }
   return(DefWindowProcW(hwnd, uMsg, wParam, lParam));
}


///////////////////////////////////////////////////////////////////////////////
// Interface


BOOL View_RegisterClass(HINSTANCE hinst) {

   s_hinst = hinst;
   s_iZoom = ZOOM_DEFAULT;
   DWORD dwZoom = Settings_GetDword(L"Zoom", 100);
   for (int i = 0; i < chDIMOF(s_anZoom); i++) {
      if (s_anZoom[i] == (int) dwZoom)
         s_iZoom = i;
   }

   WNDCLASSEXW wc = { sizeof(wc) };
   wc.lpfnWndProc = View_WndProc;
   wc.hInstance = hinst;
   wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
   wc.lpszClassName = WNDCLASS_VIEW;
   return(RegisterClassExW(&wc) != 0);
}


static PVIEW View_CreateEmpty(HWND hwndFrame, int iZoom) {

   PVIEW pv = (PVIEW) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
      sizeof(VIEW));
   if (pv == NULL)
      return(NULL);
   pv->iZoom = iZoom;
   PVIEW pvCreate = pv;
   HWND hwnd = CreateWindowExW(0, WNDCLASS_VIEW, NULL, WS_CHILD |
      WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, hwndFrame, NULL, s_hinst,
      &pvCreate);
   if (pvCreate != NULL)
      HeapFree(GetProcessHeap(), 0, pvCreate);
   return((hwnd != NULL) ? pv : NULL);
}


PVIEW View_Create(HWND hwndFrame, const VIEWPLACE* pvp, PCWSTR pszFragment) {

   PVIEW pv = View_CreateEmpty(hwndFrame, s_iZoom);
   if (pv != NULL) {
      pv->fPending = TRUE;
      pv->vpPending = *pvp;
      if (pszFragment != NULL)
         StringCchCopyW(pv->szFragment, chDIMOF(pv->szFragment), pszFragment);
   }
   return(pv);
}


PVIEW View_Duplicate(PVIEW pvFrom) {

   PVIEW pv = View_CreateEmpty(FrameOf(pvFrom), pvFrom->iZoom);
   if (pv != NULL) {
      pv->fPending = TRUE;
      View_GetPlace(pvFrom, &pv->vpPending);
      CopyMemory(pv->aBack, pvFrom->aBack, sizeof(pv->aBack));
      CopyMemory(pv->aFwd, pvFrom->aFwd, sizeof(pv->aFwd));
      pv->cBack = pvFrom->cBack;
      pv->cFwd = pvFrom->cFwd;
   }
   return(pv);
}


void View_Destroy(PVIEW pv) {

   DestroyWindow(pv->hwnd);
}


HWND View_Hwnd(PVIEW pv) {

   return(pv->hwnd);
}


PCWSTR View_Path(PVIEW pv) {

   return(pv->fPending ? pv->vpPending.szPath : pv->szPath);
}


void View_GetPlace(PVIEW pv, PVIEWPLACE pvp) {

   if (pv->fPending)
      *pvp = pv->vpPending;
   else
      View_SaveEntry(pv, pvp);
}


const MDCONTEXT* View_Context(PVIEW pv) {

   return(&pv->ctx);
}


BOOL View_IsSlow(PVIEW pv) {

   WIN32_FILE_ATTRIBUTE_DATA fad;
   return(pv->fPending && pv->vpPending.szPath[0] != 0 &&
      GetFileAttributesExW(pv->vpPending.szPath, GetFileExInfoStandard, &fad) &&
      (fad.nFileSizeHigh != 0 || fad.nFileSizeLow > SLOW_FILE_SIZE));
}


static void View_LoadPending(PVIEW pv) {

   pv->fPending = FALSE;
   View_Load(pv, pv->vpPending.szPath);
   if (!View_GoToSlug(pv, pv->szFragment, FALSE) &&
      pv->vpPending.nOrdinal >= 0)
      View_ScrollTo(pv, MdLayout_AnchorY(&pv->lay, pv->vpPending.nOrdinal,
         pv->vpPending.nPermille) + pv->cyTop, FALSE);
}


void View_Show(PVIEW pv, const RECT* prc) {

   SetWindowPos(pv->hwnd, HWND_TOP, prc->left, prc->top,
      prc->right - prc->left, prc->bottom - prc->top, SWP_NOACTIVATE);
   if (pv->fShown)
      return;
   pv->fShown = TRUE;

   if (pv->fPending) {
      // A big file takes seconds: its empty page shows up first, so that the
      // click visibly did something
      if (View_IsSlow(pv)) {
         ShowWindow(pv->hwnd, SW_SHOWNA);
         UpdateWindow(pv->hwnd);
      }
      View_LoadPending(pv);
   } else {
      View_UpdateLayout(pv);
      if (pv->szPath[0] != 0)
         View_CheckFile(pv);
      else if (!pv->fPrinting)
         View_Reload(pv);              // the recent files may have changed
   }
   ShowWindow(pv->hwnd, SW_SHOWNA);
   SetTimer(pv->hwnd, TIMER_WATCH, 1000, NULL);
}


void View_Hide(PVIEW pv) {

   if (!pv->fShown)
      return;
   pv->fShown = FALSE;
   ShowWindow(pv->hwnd, SW_HIDE);
   KillTimer(pv->hwnd, TIMER_WATCH);
   KillTimer(pv->hwnd, TIMER_ANIM);
   pv->fAnimating = FALSE;
   pv->dY = pv->dYTarget;
   pv->dThumbAlpha = pv->dPillAlpha = 0;
   pv->dwThumbUntil = pv->dwPillUntil = GetTickCount();
   View_FreeBackBuffer(pv);
}


void View_SetFocus(PVIEW pv) {

   SetFocus((FindBar_IsVisible(&pv->fb) && pv->fb.fEditFocus) ?
      FindBar_Edit(&pv->fb) : pv->hwnd);
}


void View_SetDpi(PVIEW pv, int nDpi) {

   if (nDpi == pv->nDpi)
      return;
   pv->nDpi = nDpi;
   MdCtx_SetScale(&pv->ctx, ZoomScale(pv));
   View_CreateUiFont(pv);
   if (pv->cxClient > 0)
      FindBar_Layout(&pv->fb, pv->cxClient, nDpi);
   if (pv->fShown)                     // a hidden view: when it is shown
      View_UpdateLayout(pv);
}


//////////////////////////////// End of File //////////////////////////////////
