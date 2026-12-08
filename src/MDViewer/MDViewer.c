/******************************************************************************
Module:  MDViewer.c
Notices: MD Viewer
Purpose: The viewer window. Nothing but the document is shown: no menu, no
         toolbar, no scroll bar. A thin scroll thumb and a zoom indicator
         fade in only while they are relevant.

         Mouse wheel, arrows, Page Up/Down, Space, Home/End    scroll
         Ctrl+wheel, Ctrl++, Ctrl+-, Ctrl+0                    zoom
         Drag, 2/3/4 clicks (word, paragraph, table),
         Shift+click, Ctrl+A                                   select
         Ctrl+C (formatted + plain), Ctrl+Shift+C (Markdown)   copy
         Ctrl+F, F3 / Shift+F3 (Esc closes the find bar)       find
         Click a link, Backspace / Alt+Left / Alt+Right         navigate
         F5 reload, Ctrl+O open, Ctrl+T theme, Alt+F4 close     misc
******************************************************************************/


#include "..\CmnHdr.h"
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <math.h>
#include <strsafe.h>
#include "..\MdCore\MdCore.h"
#include "About.h"
#include "DarkMode.h"
#include "FindBar.h"
#include "Gfx.h"
#include "MdAssoc.h"
#include "Print.h"
#include "Resource.h"


///////////////////////////////////////////////////////////////////////////////


#define WNDCLASS_NAME     L"MDViewer.Window"
#define APP_NAME          L"MD Viewer"
#define REG_SETTINGS      L"Software\\MDViewer"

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
#define MAX_RECENT        10          // recently opened files
#define MAX_FILE_SIZE     (16 * 1024 * 1024)   // about 4 s to show, 700 MB

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE   20
#endif

static const int s_anZoom[] = {
   50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300
};
#define ZOOM_DEFAULT      5


///////////////////////////////////////////////////////////////////////////////


typedef struct {
   WCHAR szPath[MAX_PATH];             // "" for the welcome page
   int   nOrdinal, nPermille;           // anchor of the top of the view
} HISTENTRY, *PHISTENTRY;


typedef struct {
   HWND      hwnd;
   MDCONTEXT ctx;
   MDLAYOUT  lay;
   PMDDOC    pdoc;
   double    dLayoutScale;              // scale the display list was built at

   WCHAR     szPath[MAX_PATH];          // shown file, "" for the welcome page
   BOOL      fFileOk;                   // last read succeeded
   BOOL      fLayoutFailed;             // out of memory in MdLayout_Build
   BOOL      fPrinting;                 // pdoc in use by the printing: no reload
   FILETIME  ftWrite;
   ULONGLONG cbFile;

   int       nDpi;
   int       iZoom;
   int       nTheme;                    // 0 follows Windows, 1 light, 2 dark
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
   int       iDownLink;
   POINT     ptDown;
   int       nZoomAccum;

   PMDRANGE  pFind;                     // find matches (process heap)
   int       cFind;
   int       iFindCurrent;              // -1: none
   MDPOS     posFind;                   // start of the current match, kept
   BOOL      fFindHasPos;               //   while the query is edited

   HISTENTRY aBack[MAX_HISTORY];
   int       cBack;
   HISTENTRY aFwd[MAX_HISTORY];
   int       cFwd;
} VIEWER;


static HINSTANCE g_hinst;
static VIEWER    g_v;


///////////////////////////////////////////////////////////////////////////////
// Small helpers


static int Dpi(int n) {

   return(MulDiv(n, g_v.nDpi, 96));
}


static int Em(double d) {

   return((int) (g_v.ctx.nEm * d + 0.5));
}


static double ZoomScale(void) {

   return(s_anZoom[g_v.iZoom] / 100.0 * g_v.nDpi / 96.0);
}


static int ScrollMax(void) {

   return(chMAX(0, g_v.lay.cy + g_v.cyTop + g_v.cyBottom - g_v.cyClient));
}


static int ScrollY(void) {

   return((int) floor(g_v.dY + 0.5));
}


// Client coordinates -> document (display list) coordinates
static int DocX(int x) {

   return(x - g_v.xContent);
}


static int DocY(int y) {

   return(y + ScrollY() - g_v.cyTop);
}


static int LineStep(void) {

   return(Em(2.0));
}


static int PageStep(void) {

   return(chMAX(g_v.cyClient - Em(3.0), g_v.cyClient / 2));
}


static BOOL HasSelection(void) {

   return(MdPos_Compare(&g_v.selStart, &g_v.selEnd) < 0);
}


static void Invalidate(void) {

   InvalidateRect(g_v.hwnd, NULL, FALSE);
}


///////////////////////////////////////////////////////////////////////////////
// Settings (HKCU\Software\MDViewer)


static DWORD GetSettingDword(PCWSTR pszName, DWORD dwDefault) {

   DWORD dw = 0, cb = sizeof(dw);
   if (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, pszName, RRF_RT_REG_DWORD,
      NULL, &dw, &cb) != ERROR_SUCCESS)
      dw = dwDefault;
   return(dw);
}


static void SetSettingDword(PCWSTR pszName, DWORD dw) {

   RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, pszName, REG_DWORD, &dw,
      sizeof(dw));
}


///////////////////////////////////////////////////////////////////////////////
// Recently opened files: full paths, the most recent first, in the
// REG_MULTI_SZ value "Recent". Every change rereads the value, so that
// windows open at the same time all add to one list.


typedef struct {
   int   c;
   WCHAR asz[MAX_RECENT][MAX_PATH];
} RECENT, *PRECENT;


static void Recent_Read(PRECENT pr) {

   WCHAR sz[MAX_RECENT * MAX_PATH + 2];
   DWORD cb = sizeof(sz) - 2 * sizeof(WCHAR);
   pr->c = 0;
   ZeroMemory(sz, sizeof(sz));
   if (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Recent",
      RRF_RT_REG_MULTI_SZ, NULL, sz, &cb) != ERROR_SUCCESS)
      return;
   for (PCWSTR p = sz; *p != 0 && pr->c < MAX_RECENT; p += lstrlenW(p) + 1)
      StringCchCopyW(pr->asz[pr->c++], MAX_PATH, p);
}


static void Recent_Write(const RECENT* pr) {

   WCHAR sz[MAX_RECENT * MAX_PATH + 2];
   int cch = 0;
   for (int i = 0; i < pr->c; i++) {
      StringCchCopyW(sz + cch, chDIMOF(sz) - cch, pr->asz[i]);
      cch += lstrlenW(pr->asz[i]) + 1;
   }
   sz[cch++] = 0;
   RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Recent", REG_MULTI_SZ,
      sz, cch * sizeof(WCHAR));
}


static int Recent_Find(const RECENT* pr, PCWSTR pszPath) {

   for (int i = 0; i < pr->c; i++) {
      if (lstrcmpiW(pr->asz[i], pszPath) == 0)
         return(i);
   }
   return(-1);
}


// Puts a file at the top of the list
static void Recent_Add(PCWSTR pszPath) {

   RECENT r;
   Recent_Read(&r);
   int i = Recent_Find(&r, pszPath);
   if (i == 0 && lstrcmpW(r.asz[0], pszPath) == 0)
      return;                          // already there
   if (i < 0)
      i = chMIN(r.c, MAX_RECENT - 1);
   else
      r.c--;
   MoveMemory(r.asz[1], r.asz[0], i * sizeof(r.asz[0]));
   StringCchCopyW(r.asz[0], MAX_PATH, pszPath);
   r.c = chMIN(r.c + 1, MAX_RECENT);
   Recent_Write(&r);
}


static void Recent_Remove(PCWSTR pszPath) {

   RECENT r;
   Recent_Read(&r);
   int i = Recent_Find(&r, pszPath);
   if (i < 0)
      return;
   r.c--;
   MoveMemory(r.asz[i], r.asz[i + 1], (r.c - i) * sizeof(r.asz[0]));
   Recent_Write(&r);
}


static void AppendEscaped(PWSTR psz, int cchMax, int* pcch, PCWSTR pszAdd,
   BOOL fEscape) {

   for (; *pszAdd != 0 && *pcch + 3 < cchMax; pszAdd++) {
      WCHAR c = *pszAdd;
      if (fEscape && ((c >= 0x21 && c <= 0x2F) || (c >= 0x3A && c <= 0x40) ||
         (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E)))
         psz[(*pcch)++] = L'\\';       // Markdown takes it literally
      psz[(*pcch)++] = c;
   }
   psz[*pcch] = 0;
}


// The "Recent files" section of the welcome page (process heap), or NULL
// when the list is empty. Each file links to its full path, which
// Viewer_FollowLink recognizes on the welcome page.
static PWSTR Recent_Markdown(void) {

   RECENT r;
   Recent_Read(&r);
   if (r.c == 0)
      return(NULL);
   int cchMax = r.c * (6 * MAX_PATH + 32) + 256, cch = 0;
   PWSTR psz = (PWSTR) HeapAlloc(GetProcessHeap(), 0, cchMax * sizeof(WCHAR));
   if (psz == NULL)
      return(NULL);
   psz[0] = 0;
   AppendEscaped(psz, cchMax, &cch, L"## Recent files\n\n", FALSE);
   for (int i = 0; i < r.c; i++) {
      WCHAR szDir[MAX_PATH];
      StringCchCopyW(szDir, chDIMOF(szDir), r.asz[i]);
      PathRemoveFileSpecW(szDir);
      AppendEscaped(psz, cchMax, &cch, L"- [", FALSE);
      AppendEscaped(psz, cchMax, &cch, PathFindFileNameW(r.asz[i]), TRUE);
      AppendEscaped(psz, cchMax, &cch, L"](<", FALSE);
      AppendEscaped(psz, cchMax, &cch, r.asz[i], TRUE);
      AppendEscaped(psz, cchMax, &cch, L">) \x2014 ", FALSE);
      AppendEscaped(psz, cchMax, &cch, szDir, TRUE);
      AppendEscaped(psz, cchMax, &cch, L"\n", FALSE);
   }
   AppendEscaped(psz, cchMax, &cch,
      L"\nCtrl+click a file to open it in a new window.\n", FALSE);
   return(psz);
}


///////////////////////////////////////////////////////////////////////////////


static BOOL SystemIsDark(void) {

   DWORD dw = 1, cb = sizeof(dw);
   RegGetValueW(HKEY_CURRENT_USER,
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
      L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &dw, &cb);
   return(dw == 0);
}


///////////////////////////////////////////////////////////////////////////////
// Animation: smooth scrolling and overlay fades share one timer


static void Viewer_StartAnim(void) {

   if (!g_v.fAnimating) {
      QueryPerformanceCounter(&g_v.liLast);
      SetTimer(g_v.hwnd, TIMER_ANIM, 8, NULL);
      g_v.fAnimating = TRUE;
   }
}


static void Viewer_ShowThumb(void) {

   if (ScrollMax() > 0) {
      g_v.dwThumbUntil = GetTickCount() + 900;
      Viewer_StartAnim();
   }
}


static void Viewer_ShowPill(PCWSTR pszText) {

   StringCchCopyW(g_v.szPill, chDIMOF(g_v.szPill), pszText);
   g_v.dwPillUntil = GetTickCount() + 1100;
   g_v.dPillAlpha = 1.0;
   Viewer_StartAnim();
   Invalidate();
}


static void Viewer_UpdateHover(int x, int y);


static BOOL Approach(double* pd, double dTarget, double dStep) {

   if (*pd == dTarget)
      return(FALSE);
   if (*pd < dTarget)
      *pd = chMIN(dTarget, *pd + dStep);
   else
      *pd = chMAX(dTarget, *pd - dStep);
   return(TRUE);
}


static void Viewer_Animate(void) {

   LARGE_INTEGER li;
   QueryPerformanceCounter(&li);
   double dt = (double) (li.QuadPart - g_v.liLast.QuadPart) /
      (double) g_v.liFreq.QuadPart;
   g_v.liLast = li;
   dt = chCLAMP(dt, 0.001, 0.05);

   DWORD dwNow = GetTickCount();
   BOOL fPaint = FALSE, fScrolled = FALSE;

   double d = g_v.dYTarget - g_v.dY;
   if (d != 0) {
      if (fabs(d) <= 0.5)
         g_v.dY = g_v.dYTarget;
      else
         g_v.dY += d * (1.0 - exp(-dt / 0.055));
      fPaint = fScrolled = TRUE;
   }

   BOOL fThumbOn = ((int) (g_v.dwThumbUntil - dwNow) > 0) || g_v.fThumbHot ||
      g_v.fThumbDrag;
   fPaint |= Approach(&g_v.dThumbAlpha, fThumbOn ? 1.0 : 0.0,
      dt / (fThumbOn ? 0.12 : 0.40));
   BOOL fPillOn = ((int) (g_v.dwPillUntil - dwNow) > 0);
   fPaint |= Approach(&g_v.dPillAlpha, fPillOn ? 1.0 : 0.0, dt / 0.30);

   if (fPaint)
      Invalidate();
   if (fScrolled && g_v.fTrackLeave && !g_v.fSelecting) {
      POINT pt;
      GetCursorPos(&pt);
      ScreenToClient(g_v.hwnd, &pt);
      Viewer_UpdateHover(pt.x, pt.y);
   }

   BOOL fBusy = (g_v.dY != g_v.dYTarget) || fThumbOn || fPillOn ||
      g_v.dThumbAlpha > 0 || g_v.dPillAlpha > 0;
   if (!fBusy) {
      KillTimer(g_v.hwnd, TIMER_ANIM);
      g_v.fAnimating = FALSE;
   }
}


static void Viewer_ScrollTo(double y, BOOL fSmooth) {

   y = chCLAMP(y, 0.0, (double) ScrollMax());
   g_v.dYTarget = y;
   if (!fSmooth) {
      g_v.dY = y;
      Invalidate();
   }
   Viewer_ShowThumb();
   Viewer_StartAnim();
}


static void Viewer_ScrollBy(double dy) {

   Viewer_ScrollTo(g_v.dYTarget + dy, TRUE);
}


///////////////////////////////////////////////////////////////////////////////
// Layout


static void Viewer_Metrics(void) {

   int cxSide = Em(2.4);
   g_v.cyTop = Em(1.8);
   g_v.cyBottom = Em(3.0);
   g_v.cxContent = chMIN(Em(52.0), g_v.cxClient - 2 * cxSide);
   g_v.cxContent = chMAX(g_v.cxContent, Em(8.0));
   g_v.xContent = chMAX(0, (g_v.cxClient - g_v.cxContent) / 2);
}


// Window space around the column that wide code blocks may use (display
// list coordinates), clear of the window edges and of the scroll thumb
static void Viewer_LayoutRoom(int* pxMin, int* pxMax) {

   int cxMargin = Em(1.2);
   *pxMin = chMIN(0, cxMargin - g_v.xContent);
   *pxMax = chMAX(g_v.cxContent, g_v.cxClient - g_v.xContent - cxMargin);
}


// Rebuilds the display list; the document point at client y = yKeep stays
// where it is on screen (zoom at the mouse, resize keeps the top line)
static void Viewer_Relayout(int yKeep) {

   int nOrdinal = -1, nPermille = 0;
   if (g_v.lay.pItems != NULL) {
      int yDoc = DocY(yKeep);
      if (yDoc > 0)
         MdLayout_GetAnchor(&g_v.lay, yDoc, &nOrdinal, &nPermille);
   }

   Viewer_Metrics();
   MdLayout_Free(&g_v.lay);
   g_v.fLayoutFailed = FALSE;
   if (g_v.pdoc != NULL && g_v.cxClient > 0) {
      int xMin, xMax;
      Viewer_LayoutRoom(&xMin, &xMax);
      g_v.fLayoutFailed = !MdLayout_Build(&g_v.lay, g_v.pdoc, &g_v.ctx,
         g_v.cxContent, xMin, xMax);
   }
   g_v.dLayoutScale = g_v.ctx.dScale;

   if (nOrdinal >= 0)
      g_v.dY = MdLayout_AnchorY(&g_v.lay, nOrdinal, nPermille) + g_v.cyTop -
         yKeep;
   g_v.dY = chCLAMP(g_v.dY, 0.0, (double) ScrollMax());
   g_v.dYTarget = g_v.dY;
   g_v.iHoverLink = -1;
   Invalidate();
}


static void Viewer_SetZoom(int iZoom, int yKeep) {

   WCHAR sz[16];
   iZoom = chCLAMP(iZoom, 0, (int) chDIMOF(s_anZoom) - 1);
   if (iZoom != g_v.iZoom) {
      g_v.iZoom = iZoom;
      MdCtx_SetScale(&g_v.ctx, ZoomScale());
      Viewer_Relayout(yKeep);
   }
   StringCchPrintfW(sz, chDIMOF(sz), L"%d%%", s_anZoom[g_v.iZoom]);
   Viewer_ShowPill(sz);
}


static void Viewer_CreateUiFont(void) {

   if (g_v.hfontUi != NULL)
      DeleteObject(g_v.hfontUi);
   g_v.hfontUi = CreateFontW(-Dpi(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE,
      FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_NATURAL_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}


static void Viewer_ApplyTheme(void) {

   BOOL fDark = (g_v.nTheme == 0) ? SystemIsDark() : (g_v.nTheme == 2);
   MdCtx_SetTheme(&g_v.ctx, fDark);
   DarkMode_SetWindow(g_v.hwnd, fDark);   // title bar
   DarkMode_SetApp(fDark);                // system menu
   if (FindBar_Edit() != NULL)
      InvalidateRect(FindBar_Edit(), NULL, TRUE);
   if (IsWindowVisible(g_v.hwnd) && g_v.hwnd == GetActiveWindow()) {
      // Repaints the caption with the new colors
      SendMessageW(g_v.hwnd, WM_NCACTIVATE, FALSE, 0);
      SendMessageW(g_v.hwnd, WM_NCACTIVATE, TRUE, 0);
   }
   Invalidate();
}


// Ctrl+T: light <-> dark, remembered
static void Viewer_ToggleTheme(void) {

   g_v.nTheme = g_v.ctx.fDark ? 1 : 2;
   SetSettingDword(L"Theme", g_v.nTheme);
   Viewer_ApplyTheme();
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

   HRSRC hrsrc = FindResourceW(g_hinst, MAKEINTRESOURCEW(IDR_WELCOME),
      MAKEINTRESOURCEW(10) /* RT_RCDATA */);
   HGLOBAL hg = (hrsrc != NULL) ? LoadResource(g_hinst, hrsrc) : NULL;
   PCSTR pb = (hg != NULL) ? (PCSTR) LockResource(hg) : NULL;
   int cb = (pb != NULL) ? (int) SizeofResource(g_hinst, hrsrc) : 0;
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
   if (pdoc != NULL && SUCCEEDED(LoadIconWithScaleDown(g_hinst,
      MAKEINTRESOURCEW(IDI_MDVIEWER), 256, 256, &hicon))) {
      MdDoc_SetImageIcon(pdoc, L"mdviewer:icon", hicon);
      DestroyIcon(hicon);
   }
   return(pdoc);
}


static void Viewer_SetTitle(void) {

   WCHAR sz[MAX_PATH + 32];
   if (g_v.szPath[0] == 0)
      StringCchCopyW(sz, chDIMOF(sz), APP_NAME);
   else
      StringCchPrintfW(sz, chDIMOF(sz), L"%s - " APP_NAME,
         PathFindFileNameW(g_v.szPath));
   SetWindowTextW(g_v.hwnd, sz);
}


static void Viewer_FindRun(BOOL fRestart, BOOL fScroll);


// Shows a file (full path), or the welcome page for ""
static void Viewer_Load(PCWSTR pszPath) {

   PMDDOC pdoc = NULL;
   WCHAR szPath[MAX_PATH];
   StringCchCopyW(szPath, chDIMOF(szPath), pszPath);
   BOOL fSamePath = (lstrcmpiW(szPath, g_v.szPath) == 0);

   g_v.fFileOk = FALSE;
   HCURSOR hcurOld = NULL;
   if (szPath[0] == 0) {
      pdoc = LoadWelcome();
   } else {
      POINT pt;                         // big files take a while
      GetCursorPos(&pt);
      if (WindowFromPoint(pt) == g_v.hwnd)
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
         g_v.ftWrite = ft;
         g_v.cbFile = cb;
         g_v.fFileOk = TRUE;
         if (pdoc == NULL && dwErr == ERROR_SUCCESS)
            dwErr = ERROR_NOT_ENOUGH_MEMORY;
      }
      if (pdoc == NULL)
         pdoc = MakeErrorDoc(szPath, dwErr);
      else if (!fSamePath)
         Recent_Add(szPath);           // not on reloads: keeps the order
   }

   MdLayout_Free(&g_v.lay);
   MdDoc_Destroy(g_v.pdoc);
   g_v.pdoc = pdoc;
   StringCchCopyW(g_v.szPath, chDIMOF(g_v.szPath), szPath);
   ZeroMemory(&g_v.selStart, sizeof(g_v.selStart));
   ZeroMemory(&g_v.selEnd, sizeof(g_v.selEnd));
   g_v.fHasAnchor = FALSE;
   g_v.iHoverLink = -1;
   g_v.dY = g_v.dYTarget = 0;

   RECT rc;
   GetClientRect(g_v.hwnd, &rc);
   if (rc.right > 0 && rc.bottom > 0) {
      g_v.cxClient = rc.right;
      g_v.cyClient = rc.bottom;
   }
   Viewer_Relayout(0);
   if (g_v.fLayoutFailed && szPath[0] != 0) {
      // No memory for the page of a huge file: say so, not an empty window
      pdoc = MakeErrorDoc(szPath, ERROR_NOT_ENOUGH_MEMORY);
      if (pdoc != NULL) {
         MdDoc_Destroy(g_v.pdoc);
         g_v.pdoc = pdoc;
         Viewer_Relayout(0);
      }
   }
   Viewer_SetTitle();
   Viewer_FindRun(!fSamePath, FALSE);    // matches of the new text
   if (hcurOld != NULL)
      SetCursor(hcurOld);
}


static void Viewer_Reload(void) {

   double dY = g_v.dYTarget;
   int cBack = g_v.cBack, cFwd = g_v.cFwd;
   Viewer_Load(g_v.szPath);
   g_v.cBack = cBack;
   g_v.cFwd = cFwd;
   g_v.dY = g_v.dYTarget = chCLAMP(dY, 0.0, (double) ScrollMax());
   Invalidate();
}


// Auto-reload: the file changed on disk (or became readable)
static void Viewer_CheckFile(void) {

   WIN32_FILE_ATTRIBUTE_DATA fad;
   if (g_v.fPrinting || g_v.szPath[0] == 0 ||
      !GetFileAttributesExW(g_v.szPath, GetFileExInfoStandard, &fad))
      return;
   ULONGLONG cb = ((ULONGLONG) fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
   if (g_v.fFileOk && cb == g_v.cbFile &&
      CompareFileTime(&fad.ftLastWriteTime, &g_v.ftWrite) == 0)
      return;
   if (!g_v.fFileOk) {
      DWORD cbRead, dwErr;
      FILETIME ft;
      PBYTE pb = ReadWholeFile(g_v.szPath, &cbRead, &ft, &dwErr);
      if (pb == NULL)
         return;                       // still unreadable
      HeapFree(GetProcessHeap(), 0, pb);
   }
   Viewer_Reload();
}


///////////////////////////////////////////////////////////////////////////////
// History and navigation


static void Viewer_SaveEntry(PHISTENTRY pe) {

   StringCchCopyW(pe->szPath, chDIMOF(pe->szPath), g_v.szPath);
   pe->nOrdinal = -1;
   pe->nPermille = 0;
   int yDoc = (int) (g_v.dYTarget + 0.5) - g_v.cyTop;
   if (yDoc > 0)
      MdLayout_GetAnchor(&g_v.lay, yDoc, &pe->nOrdinal, &pe->nPermille);
}


static void Viewer_PushEntry(PHISTENTRY a, int* pc) {

   if (*pc == MAX_HISTORY) {
      MoveMemory(a, a + 1, sizeof(HISTENTRY) * (MAX_HISTORY - 1));
      (*pc)--;
   }
   Viewer_SaveEntry(&a[(*pc)++]);
}


static void Viewer_GoHistory(BOOL fBack) {

   PHISTENTRY aFrom = fBack ? g_v.aBack : g_v.aFwd;
   int* pcFrom = fBack ? &g_v.cBack : &g_v.cFwd;
   PHISTENTRY aTo = fBack ? g_v.aFwd : g_v.aBack;
   int* pcTo = fBack ? &g_v.cFwd : &g_v.cBack;
   if (*pcFrom == 0)
      return;

   HISTENTRY e = aFrom[--(*pcFrom)];
   Viewer_PushEntry(aTo, pcTo);
   BOOL fSame = (lstrcmpiW(e.szPath, g_v.szPath) == 0);
   if (!fSame) {
      int cBack = g_v.cBack, cFwd = g_v.cFwd;
      Viewer_Load(e.szPath);
      g_v.cBack = cBack;
      g_v.cFwd = cFwd;
   }
   double y = 0;
   if (e.nOrdinal >= 0)
      y = MdLayout_AnchorY(&g_v.lay, e.nOrdinal, e.nPermille) + g_v.cyTop;
   Viewer_ScrollTo(y, fSame);
}


static BOOL Viewer_GoToSlug(PCWSTR pszSlug, BOOL fSmooth) {

   WCHAR sz[256];
   if (g_v.pdoc == NULL || pszSlug == NULL || *pszSlug == 0)
      return(FALSE);
   StringCchCopyW(sz, chDIMOF(sz), pszSlug);
   UrlUnescapeW(sz, NULL, NULL, URL_UNESCAPE_INPLACE);
   int nOrdinal = MdDoc_FindHeading(g_v.pdoc, sz);
   if (nOrdinal < 0)
      return(FALSE);
   Viewer_ScrollTo(MdLayout_AnchorY(&g_v.lay, nOrdinal, 0) + g_v.cyTop -
      Em(1.0), fSmooth);
   return(TRUE);
}


// Opens a file in this window, optionally scrolled to a heading
static void Viewer_Open(PCWSTR pszPath, PCWSTR pszFragment, BOOL fHistory) {

   WCHAR szFull[MAX_PATH];
   if (GetFullPathNameW(pszPath, chDIMOF(szFull), szFull, NULL) == 0)
      StringCchCopyW(szFull, chDIMOF(szFull), pszPath);

   if (fHistory) {
      Viewer_PushEntry(g_v.aBack, &g_v.cBack);
      g_v.cFwd = 0;
   }
   if (lstrcmpiW(szFull, g_v.szPath) != 0 || !g_v.fFileOk) {
      int cBack = g_v.cBack, cFwd = g_v.cFwd;
      Viewer_Load(szFull);
      g_v.cBack = cBack;
      g_v.cFwd = cFwd;
      Viewer_GoToSlug(pszFragment, FALSE);
   } else {
      Viewer_GoToSlug(pszFragment, TRUE);
   }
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


static void Viewer_OpenLocal(HWND hwnd, PCWSTR pszPath, PCWSTR pszFragment) {

   DWORD dwAttr = GetFileAttributesW(pszPath);
   if (dwAttr == INVALID_FILE_ATTRIBUTES) {
      MessageBeep(MB_ICONWARNING);
   } else if (dwAttr & FILE_ATTRIBUTE_DIRECTORY) {
      ShellExecuteW(hwnd, NULL, pszPath, NULL, NULL, SW_SHOWNORMAL);
   } else if (IsMarkdownFile(pszPath)) {
      Viewer_Open(pszPath, pszFragment, TRUE);
   } else if (AssocIsDangerous(pszPath)) {
      // Never run programs from a document: show them in Explorer instead
      PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(pszPath);
      if (pidl != NULL) {
         SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
         ILFree(pidl);
      }
   } else {
      ShellExecuteW(hwnd, NULL, pszPath, NULL, NULL, SW_SHOWNORMAL);
   }
}


// Asks whether a recent file that no longer exists leaves the list
static BOOL AskRemoveRecent(HWND hwnd, PCWSTR pszPath) {

   BOOL fIt = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN);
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


static void Viewer_OpenNewWindow(HWND hwnd, PCWSTR pszPath) {

   WCHAR szExe[MAX_PATH], szArgs[MAX_PATH + 2];
   GetModuleFileNameW(NULL, szExe, chDIMOF(szExe));
   StringCchPrintfW(szArgs, chDIMOF(szArgs), L"\"%s\"", pszPath);
   ShellExecuteW(hwnd, NULL, szExe, szArgs, NULL, SW_SHOWNORMAL);
}


// A file of the welcome page's "Recent files": opens it here or, with Ctrl,
// in a new window; offers to forget a file that is gone
static void Viewer_OpenRecent(HWND hwnd, PCWSTR pszPath, BOOL fNewWindow) {

   if (GetFileAttributesW(pszPath) == INVALID_FILE_ATTRIBUTES) {
      if (AskRemoveRecent(hwnd, pszPath)) {
         Recent_Remove(pszPath);
         Viewer_Reload();              // the welcome page without it
      }
   } else if (fNewWindow) {
      Viewer_OpenNewWindow(hwnd, pszPath);
   } else {
      Viewer_Open(pszPath, NULL, TRUE);
   }
}


static BOOL IsFullPath(PCWSTR psz) {

   return((psz[0] != 0 && psz[1] == L':' && psz[2] == L'\\') ||
      (psz[0] == L'\\' && psz[1] == L'\\'));
}


static void Viewer_FollowLink(HWND hwnd, int iLink, BOOL fNewWindow) {

   PCWSTR pszUrl = MdDoc_LinkUrl(g_v.pdoc, iLink);
   if (pszUrl == NULL || *pszUrl == 0)
      return;

   if (g_v.szPath[0] == 0 && IsFullPath(pszUrl)) {
      Viewer_OpenRecent(hwnd, pszUrl, fNewWindow);   // only the welcome page
      return;                                         //   links full paths
   }

   if (pszUrl[0] == L'#') {
      Viewer_PushEntry(g_v.aBack, &g_v.cBack);
      if (Viewer_GoToSlug(pszUrl + 1, TRUE))
         g_v.cFwd = 0;
      else
         g_v.cBack--;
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
         (g_v.szPath[0] == 0 &&     // only the built-in welcome page
            lstrcmpiW(pszUrl, L"ms-settings:defaultapps") == 0)) {
         ShellExecuteW(hwnd, NULL, pszUrl, NULL, NULL, SW_SHOWNORMAL);
      } else if (StrCmpNIW(pszUrl, L"file:", 5) == 0) {
         WCHAR szPath[MAX_PATH];
         DWORD cch = chDIMOF(szPath);
         if (SUCCEEDED(PathCreateFromUrlW(pszUrl, szPath, &cch, 0)))
            Viewer_OpenLocal(hwnd, szPath, NULL);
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
      LinkRoot(g_v.pdoc->szBaseDir, szBase, chDIMOF(szBase));
      while (*pszRel == L'\\')
         pszRel++;
   } else {
      StringCchCopyW(szBase, chDIMOF(szBase), g_v.pdoc->szBaseDir);
   }
   if (PathIsRelativeW(pszRel) || pszRel != sz) {
      if (PathCombineW(szPath, szBase, pszRel) == NULL)
         return;
   } else {
      StringCchCopyW(szPath, chDIMOF(szPath), pszRel);
   }
   Viewer_OpenLocal(hwnd, szPath, pszFragment);
}


///////////////////////////////////////////////////////////////////////////////
// Overlays


static void Viewer_ThumbGeometry(int* pyTrack, int* pcyTrack, int* pcyThumb) {

   int cyDoc = g_v.lay.cy + g_v.cyTop + g_v.cyBottom;
   *pyTrack = Dpi(3);
   *pcyTrack = g_v.cyClient - 2 * Dpi(3);
   *pcyThumb = chMAX(Dpi(36), MulDiv(*pcyTrack, g_v.cyClient,
      chMAX(cyDoc, 1)));
   *pcyThumb = chMIN(*pcyThumb, *pcyTrack);
}


static BOOL Viewer_ThumbRect(RECT* prc) {

   int nMax = ScrollMax(), yTrack, cyTrack, cyThumb;
   if (nMax <= 0)
      return(FALSE);
   Viewer_ThumbGeometry(&yTrack, &cyTrack, &cyThumb);
   int y = yTrack + (int) ((cyTrack - cyThumb) * (g_v.dY / nMax) + 0.5);
   int cx = g_v.fThumbHot || g_v.fThumbDrag ? Dpi(8) : Dpi(5);
   prc->right = g_v.cxClient - Dpi(3);
   prc->left = prc->right - cx;
   prc->top = y;
   prc->bottom = y + cyThumb;
   return(TRUE);
}


static BOOL Viewer_InThumbZone(int x) {

   return(ScrollMax() > 0 && x >= g_v.cxClient - Dpi(16));
}


static void Viewer_PaintOverlays(HDC hdc) {

   RECT rc;
   if (g_v.dThumbAlpha > 0.01 && Viewer_ThumbRect(&rc)) {
      double dMax = (g_v.fThumbHot || g_v.fThumbDrag) ? 220 : 150;
      Gfx_BlendRoundRect(hdc, &rc, (rc.right - rc.left) / 2,
         g_v.ctx.acr[MDC_THUMB], (BYTE) (g_v.dThumbAlpha * dMax), NULL, NULL,
         0);
   }

   if (g_v.dPillAlpha > 0.01 && g_v.szPill[0] != 0) {
      SIZE size;
      HGDIOBJ hfontOld = SelectObject(hdc, g_v.hfontUi);
      GetTextExtentPoint32W(hdc, g_v.szPill, lstrlenW(g_v.szPill), &size);
      SelectObject(hdc, hfontOld);
      int cx = size.cx + Dpi(28), cy = size.cy + Dpi(12);
      rc.left = (g_v.cxClient - cx) / 2;
      rc.top = g_v.cyClient - cy - Dpi(28);
      rc.right = rc.left + cx;
      rc.bottom = rc.top + cy;
      Gfx_BlendRoundRect(hdc, &rc, cy / 2, g_v.ctx.acr[MDC_TEXT],
         (BYTE) (g_v.dPillAlpha * 225), g_v.szPill, g_v.hfontUi,
         g_v.ctx.acr[MDC_BG]);
   }
}


///////////////////////////////////////////////////////////////////////////////
// Selection


static BOOL Viewer_HitPos(int x, int y, PMDPOS ppos) {

   if (g_v.lay.pItems == NULL)
      return(FALSE);
   return(MdLayout_HitPos(&g_v.lay, &g_v.ctx, DocX(x), DocY(y), ppos));
}


// The unit of selection mode nMode around ppos: 1 the position itself,
// 2 the word, 3 the paragraph (or table cell), 4 the whole table (outside
// tables: the paragraph)
static void Viewer_UnitRange(int nMode, const MDPOS* ppos, PMDPOS pStart,
   PMDPOS pEnd) {

   *pStart = *pEnd = *ppos;
   if (nMode == 2)
      MdDoc_WordRange(g_v.pdoc, ppos, pStart, pEnd);
   else if (nMode >= 3 &&
      !(nMode == 4 && MdDoc_TableRange(g_v.pdoc, ppos, pStart, pEnd)))
      MdDoc_BlockRange(g_v.pdoc, ppos, pStart, pEnd);
}


static void Viewer_ExtendSelection(const MDPOS* ppos) {

   MDPOS s = *ppos, e = *ppos;
   Viewer_UnitRange(g_v.nSelMode, ppos, &s, &e);

   if (MdPos_Compare(&s, &g_v.posAnchor0) < 0) {
      g_v.selStart = s;
      g_v.selEnd = g_v.posAnchor1;
   } else {
      g_v.selStart = g_v.posAnchor0;
      g_v.selEnd = (MdPos_Compare(&e, &g_v.posAnchor1) > 0) ? e :
         g_v.posAnchor1;
   }
   Invalidate();
}


static void Viewer_ClearSelection(void) {

   g_v.selEnd = g_v.selStart;
   g_v.fHasAnchor = FALSE;
   Invalidate();
}


static void Viewer_SelectAll(void) {

   if (g_v.pdoc == NULL)
      return;
   MdDoc_AllRange(g_v.pdoc, &g_v.selStart, &g_v.selEnd);
   g_v.posAnchor0 = g_v.posAnchor1 = g_v.selStart;
   g_v.fHasAnchor = TRUE;
   Invalidate();
}


static void Viewer_Copy(BOOL fMarkdownSource) {

   if (!HasSelection() || g_v.pdoc == NULL)
      return;
   if (MdExport_ToClipboard(g_v.hwnd, g_v.pdoc, &g_v.selStart, &g_v.selEnd,
      fMarkdownSource))
      Viewer_ShowPill(fMarkdownSource ? L"Markdown copied" : L"Copied");
}


// Copy (menu, Ctrl+C, Ctrl+Shift+C): the selection, or the whole document
// when nothing is selected
static void Viewer_CopyOrAll(BOOL fMarkdownSource) {

   if (g_v.pdoc == NULL)
      return;
   if (HasSelection()) {
      Viewer_Copy(fMarkdownSource);
      return;
   }
   MDPOS posStart, posEnd;
   MdDoc_AllRange(g_v.pdoc, &posStart, &posEnd);
   if (MdExport_ToClipboard(g_v.hwnd, g_v.pdoc, &posStart, &posEnd,
      fMarkdownSource))
      Viewer_ShowPill(fMarkdownSource ? L"Document Markdown copied" :
         L"Document copied");
}


// Auto-scroll while dragging a selection above or below the window
static void Viewer_DragScroll(void) {

   if (!g_v.fSelecting) {
      KillTimer(g_v.hwnd, TIMER_DRAG);
      return;
   }
   POINT pt;
   GetCursorPos(&pt);
   ScreenToClient(g_v.hwnd, &pt);
   int dy = 0;
   if (pt.y < 0)
      dy = pt.y;
   else if (pt.y >= g_v.cyClient)
      dy = pt.y - g_v.cyClient + 1;
   if (dy == 0)
      return;

   double dStep = chCLAMP(dy * 0.5, -(double) g_v.cyClient / 2,
      (double) g_v.cyClient / 2);
   Viewer_ScrollTo(g_v.dY + dStep, FALSE);
   MDPOS pos;
   if (Viewer_HitPos(pt.x, chCLAMP(pt.y, 0, g_v.cyClient - 1), &pos))
      Viewer_ExtendSelection(&pos);
}


///////////////////////////////////////////////////////////////////////////////
// Find


// Scrolls the current match into view (centered) when it is hidden, also
// behind the find bar
static void Viewer_FindReveal(void) {

   RECT rc;
   if (g_v.iFindCurrent < 0 || g_v.lay.pItems == NULL ||
      !MdLayout_RangeRect(&g_v.lay, &g_v.ctx, &g_v.pFind[g_v.iFindCurrent],
      &rc))
      return;
   double yTop = rc.top + g_v.cyTop - g_v.dYTarget;
   double yBottom = rc.bottom + g_v.cyTop - g_v.dYTarget;
   if (yTop < FindBar_Bottom() + Dpi(8) || yBottom > g_v.cyClient - Dpi(16))
      Viewer_ScrollTo(rc.top + g_v.cyTop -
         (g_v.cyClient - (rc.bottom - rc.top)) / 2.0, TRUE);
}


static void Viewer_FindSetCurrent(int k) {

   g_v.iFindCurrent = k;
   g_v.posFind = g_v.pFind[k].posStart;
   g_v.fFindHasPos = TRUE;
}


// Searches the query again. The current match becomes the first one from
// the current match (so typing refines it) or, with fRestart, from the top
// of the view.
static void Viewer_FindRun(BOOL fRestart, BOOL fScroll) {

   WCHAR szQuery[256];
   FindBar_GetQuery(szQuery, chDIMOF(szQuery));
   if (g_v.pFind != NULL)
      HeapFree(GetProcessHeap(), 0, g_v.pFind);
   g_v.pFind = NULL;
   g_v.cFind = 0;
   g_v.iFindCurrent = -1;

   if (!FindBar_IsVisible() || szQuery[0] == 0)
      g_v.fFindHasPos = FALSE;
   else if (g_v.pdoc != NULL)
      g_v.cFind = MdDoc_Find(g_v.pdoc, szQuery, &g_v.pFind);

   if (g_v.cFind > 0) {
      MDPOS posFrom;
      BOOL fFrom = !fRestart && g_v.fFindHasPos;
      if (fFrom)
         posFrom = g_v.posFind;
      else
         fFrom = Viewer_HitPos(g_v.xContent, 0, &posFrom);
      int lo = 0, hi = g_v.cFind;
      while (fFrom && lo < hi) {
         int mid = (lo + hi) / 2;
         if (MdPos_Compare(&g_v.pFind[mid].posStart, &posFrom) < 0)
            lo = mid + 1;
         else
            hi = mid;
      }
      Viewer_FindSetCurrent((lo < g_v.cFind) ? lo : 0);
      if (fScroll)
         Viewer_FindReveal();
   }
   FindBar_SetResult(g_v.iFindCurrent, g_v.cFind);
   Invalidate();
}


static void Viewer_FindOpen(void) {

   BOOL fWasVisible = FindBar_IsVisible();
   FindBar_Show();
   if (!fWasVisible)
      Viewer_FindRun(TRUE, TRUE);
}


static void Viewer_FindClose(void) {

   FindBar_Hide();
   Viewer_FindRun(FALSE, FALSE);          // drops the matches
   SetFocus(g_v.hwnd);
}


static void Viewer_FindStep(int nDir) {

   if (!FindBar_IsVisible()) {
      Viewer_FindOpen();
      return;
   }
   if (g_v.cFind == 0)
      return;
   Viewer_FindSetCurrent((g_v.iFindCurrent + nDir + g_v.cFind) % g_v.cFind);
   Viewer_FindReveal();
   FindBar_SetResult(g_v.iFindCurrent, g_v.cFind);
   Invalidate();
}


///////////////////////////////////////////////////////////////////////////////
// Window placement


static int Viewer_PlaceWindow(HWND hwnd) {

   WINDOWPLACEMENT wp = { sizeof(wp) };
   DWORD cb = sizeof(wp);
   BOOL fSaved = (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Placement",
      RRF_RT_REG_BINARY, NULL, &wp, &cb) == ERROR_SUCCESS) &&
      cb == sizeof(wp) && wp.length == sizeof(wp);

   if (!fSaved) {
      MONITORINFO mi = { sizeof(mi) };
      POINT pt;
      GetCursorPos(&pt);
      GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
      int cxWork = mi.rcWork.right - mi.rcWork.left;
      int cyWork = mi.rcWork.bottom - mi.rcWork.top;
      int cx = chMIN(Dpi(960), cxWork - Dpi(40));
      int cy = chMIN(Dpi(1100), cyWork - Dpi(32));
      SetWindowPos(hwnd, NULL, mi.rcWork.left + (cxWork - cx) / 2,
         mi.rcWork.top + (cyWork - cy) / 2, cx, cy,
         SWP_NOZORDER | SWP_NOACTIVATE);
      wp.length = sizeof(wp);
      GetWindowPlacement(hwnd, &wp);
      wp.showCmd = SW_SHOWNORMAL;
   }

   // Cascade over other viewer windows at the same place
   for (int n = 0; n < 16; n++) {
      BOOL fClash = FALSE;
      HWND hwndOther = NULL;
      while (!fClash && (hwndOther = FindWindowExW(NULL, hwndOther,
         WNDCLASS_NAME, NULL)) != NULL) {
         WINDOWPLACEMENT wpo = { sizeof(wpo) };
         if (hwndOther != hwnd && GetWindowPlacement(hwndOther, &wpo) &&
            abs(wpo.rcNormalPosition.left - wp.rcNormalPosition.left) < 4 &&
            abs(wpo.rcNormalPosition.top - wp.rcNormalPosition.top) < 4)
            fClash = TRUE;
      }
      if (!fClash)
         break;
      OffsetRect(&wp.rcNormalPosition, Dpi(28), Dpi(28));
   }

   int nShow = (wp.showCmd == SW_SHOWMAXIMIZED) ? SW_SHOWMAXIMIZED :
      SW_SHOWNORMAL;
   wp.showCmd = SW_HIDE;
   wp.flags = 0;
   SetWindowPlacement(hwnd, &wp);
   return(nShow);
}


static void Viewer_SavePlacement(HWND hwnd) {

   WINDOWPLACEMENT wp = { sizeof(wp) };
   if (GetWindowPlacement(hwnd, &wp))
      RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Placement",
         REG_BINARY, &wp, sizeof(wp));
   SetSettingDword(L"Zoom", s_anZoom[g_v.iZoom]);
}


///////////////////////////////////////////////////////////////////////////////
// Message handlers


static BOOL Viewer_OnCreate(HWND hwnd, LPCREATESTRUCT pcs) {

   UNREFERENCED_PARAMETER(pcs);
   g_v.hwnd = hwnd;
   g_v.nDpi = GetDpiForWindow(hwnd);
   g_v.iHoverLink = g_v.iDownLink = -1;
   QueryPerformanceFrequency(&g_v.liFreq);

   MdCtx_Init(&g_v.ctx);
   MdCtx_SetScale(&g_v.ctx, ZoomScale());
   Viewer_ApplyTheme();
   Viewer_CreateUiFont();
   FindBar_Create(hwnd);
   g_v.iFindCurrent = -1;

   HMENU hmenuSys = GetSystemMenu(hwnd, FALSE);
   AppendMenuW(hmenuSys, MF_SEPARATOR, 0, NULL);
   AppendMenuW(hmenuSys, MF_STRING, IDM_ABOUT, About_MenuText());

   DragAcceptFiles(hwnd, TRUE);
   SetTimer(hwnd, TIMER_WATCH, 1000, NULL);
   return(TRUE);
}


static void Viewer_OnDestroy(HWND hwnd) {

   Viewer_SavePlacement(hwnd);
   KillTimer(hwnd, TIMER_ANIM);
   KillTimer(hwnd, TIMER_WATCH);
   KillTimer(hwnd, TIMER_DRAG);
   MdLayout_Free(&g_v.lay);
   MdDoc_Destroy(g_v.pdoc);
   g_v.pdoc = NULL;
   if (g_v.pFind != NULL)
      HeapFree(GetProcessHeap(), 0, g_v.pFind);
   g_v.pFind = NULL;
   g_v.cFind = 0;
   FindBar_Destroy();
   MdCtx_Destroy(&g_v.ctx);
   if (g_v.hdcBack != NULL) {
      SelectObject(g_v.hdcBack, g_v.hbmBackOld);
      DeleteObject(g_v.hbmBack);
      DeleteDC(g_v.hdcBack);
      g_v.hdcBack = NULL;
   }
   if (g_v.hfontUi != NULL)
      DeleteObject(g_v.hfontUi);
   PostQuitMessage(0);
}


static void Viewer_OnSize(HWND hwnd, UINT state, int cx, int cy) {

   UNREFERENCED_PARAMETER(hwnd);
   if (state == SIZE_MINIMIZED || cx <= 0 || cy <= 0)
      return;
   g_v.cxClient = cx;
   g_v.cyClient = cy;
   FindBar_Layout(cx, g_v.nDpi);
   Viewer_Metrics();
   int xMin, xMax;
   Viewer_LayoutRoom(&xMin, &xMax);
   if (g_v.lay.pItems == NULL || g_v.lay.cx != g_v.cxContent ||
      g_v.dLayoutScale != g_v.ctx.dScale ||
      (g_v.lay.fWide && (g_v.lay.xMin != xMin || g_v.lay.xMax != xMax))) {
      Viewer_Relayout(0);
   } else {
      g_v.dY = g_v.dYTarget = chCLAMP(g_v.dYTarget, 0.0, (double) ScrollMax());
      Invalidate();
   }
}


static void Viewer_OnDpiChanged(HWND hwnd, int nDpi, const RECT* prc) {

   g_v.nDpi = nDpi;
   MdCtx_SetScale(&g_v.ctx, ZoomScale());
   Viewer_CreateUiFont();
   FindBar_Layout(g_v.cxClient, nDpi);
   SetWindowPos(hwnd, NULL, prc->left, prc->top, prc->right - prc->left,
      prc->bottom - prc->top, SWP_NOZORDER | SWP_NOACTIVATE);
   if (g_v.dLayoutScale != g_v.ctx.dScale)
      Viewer_Relayout(0);
}


static BOOL Viewer_OnEraseBkgnd(HWND hwnd, HDC hdc) {

   UNREFERENCED_PARAMETER(hwnd);
   UNREFERENCED_PARAMETER(hdc);
   return(TRUE);                       // everything is painted in WM_PAINT
}


static BOOL Viewer_EnsureBackBuffer(HDC hdc) {

   if (g_v.hdcBack != NULL && g_v.cxBack >= g_v.cxClient &&
      g_v.cyBack >= g_v.cyClient)
      return(TRUE);
   if (g_v.hdcBack != NULL) {
      SelectObject(g_v.hdcBack, g_v.hbmBackOld);
      DeleteObject(g_v.hbmBack);
      DeleteDC(g_v.hdcBack);
      g_v.hdcBack = NULL;
   }
   g_v.cxBack = chMAX(g_v.cxClient, g_v.cxBack);
   g_v.cyBack = chMAX(g_v.cyClient, g_v.cyBack);
   g_v.hdcBack = CreateCompatibleDC(hdc);
   g_v.hbmBack = CreateCompatibleBitmap(hdc, g_v.cxBack, g_v.cyBack);
   if (g_v.hdcBack == NULL || g_v.hbmBack == NULL) {
      if (g_v.hbmBack != NULL) DeleteObject(g_v.hbmBack);
      if (g_v.hdcBack != NULL) DeleteDC(g_v.hdcBack);
      g_v.hdcBack = NULL;
      g_v.hbmBack = NULL;
      g_v.cxBack = g_v.cyBack = 0;
      return(FALSE);
   }
   g_v.hbmBackOld = SelectObject(g_v.hdcBack, g_v.hbmBack);
   return(TRUE);
}


static void Viewer_OnPaint(HWND hwnd) {

   PAINTSTRUCT ps;
   HDC hdc = BeginPaint(hwnd, &ps);
   if (g_v.cxClient > 0 && g_v.cyClient > 0 && Viewer_EnsureBackBuffer(hdc)) {
      HDC hdcB = g_v.hdcBack;
      RECT rc = { 0, 0, g_v.cxClient, g_v.cyClient };
      SetDCBrushColor(hdcB, g_v.ctx.acr[MDC_BG]);
      FillRect(hdcB, &rc, (HBRUSH) GetStockObject(DC_BRUSH));

      if (g_v.pdoc != NULL && g_v.lay.pItems != NULL) {
         int y = ScrollY();
         BOOL fSel = HasSelection();
         MDHILITE hl = { g_v.pFind, g_v.cFind, g_v.iFindCurrent };
         MdPaint(hdcB, &g_v.lay, g_v.pdoc, &g_v.ctx, g_v.xContent,
            g_v.cyTop - y, y - g_v.cyTop, y - g_v.cyTop + g_v.cyClient,
            g_v.iHoverLink, fSel ? &g_v.selStart : NULL,
            fSel ? &g_v.selEnd : NULL, &hl);
      }
      Viewer_PaintOverlays(hdcB);
      FindBar_Paint(hdcB, &g_v.ctx);
      BitBlt(hdc, ps.rcPaint.left, ps.rcPaint.top,
         ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
         hdcB, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
   }
   EndPaint(hwnd, &ps);
}


static void Viewer_OnTimer(HWND hwnd, UINT id) {

   UNREFERENCED_PARAMETER(hwnd);
   switch (id) {
   case TIMER_ANIM:  Viewer_Animate();    break;
   case TIMER_WATCH: Viewer_CheckFile();  break;
   case TIMER_DRAG:  Viewer_DragScroll(); break;
   }
}


static void Viewer_OnMouseWheel(HWND hwnd, int xPos, int yPos, int zDelta,
   UINT fwKeys) {

   if (fwKeys & MK_CONTROL) {
      POINT pt = { xPos, yPos };
      ScreenToClient(hwnd, &pt);
      g_v.nZoomAccum += zDelta;
      int nSteps = g_v.nZoomAccum / WHEEL_DELTA;
      if (nSteps != 0) {
         g_v.nZoomAccum -= nSteps * WHEEL_DELTA;
         Viewer_SetZoom(g_v.iZoom + nSteps, chCLAMP(pt.y, 0, g_v.cyClient));
      }
      return;
   }
   g_v.nZoomAccum = 0;

   UINT uLines = 3;
   SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &uLines, 0);
   double dSteps = -(double) zDelta / WHEEL_DELTA;
   if (uLines == WHEEL_PAGESCROLL)
      Viewer_ScrollBy(dSteps * PageStep());
   else
      Viewer_ScrollBy(dSteps * uLines * LineStep());
}


static void Viewer_UpdateHover(int x, int y) {

   int iLink = -1;
   BOOL fHot = g_v.fThumbDrag;
   if (x >= 0 && y >= 0 && x < g_v.cxClient && y < g_v.cyClient &&
      !FindBar_HitTest(x, y)) {
      if (Viewer_InThumbZone(x))
         fHot = TRUE;
      else if (!g_v.fSelecting && g_v.lay.pItems != NULL)
         iLink = MdLayout_HitLink(&g_v.lay, DocX(x), DocY(y));
   }
   if (iLink != g_v.iHoverLink) {
      g_v.iHoverLink = iLink;
      Invalidate();
   }
   if (fHot != g_v.fThumbHot) {
      g_v.fThumbHot = fHot;
      Viewer_StartAnim();
      Invalidate();
   }
}


static void Viewer_DragThumb(int y) {

   int nMax = ScrollMax(), yTrack, cyTrack, cyThumb;
   if (nMax <= 0)
      return;
   Viewer_ThumbGeometry(&yTrack, &cyTrack, &cyThumb);
   double d = (double) (y - g_v.dyThumbGrab - yTrack) /
      chMAX(1, cyTrack - cyThumb);
   Viewer_ScrollTo(d * nMax, FALSE);
}


static void Viewer_OnMouseMove(HWND hwnd, int x, int y, UINT keyFlags) {

   UNREFERENCED_PARAMETER(keyFlags);
   if (!g_v.fTrackLeave) {
      TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
      TrackMouseEvent(&tme);
      g_v.fTrackLeave = TRUE;
   }
   if (g_v.fThumbDrag) {
      Viewer_DragThumb(y);
      return;
   }
   if (g_v.fSelecting) {
      if (abs(x - g_v.ptDown.x) > GetSystemMetrics(SM_CXDRAG) ||
         abs(y - g_v.ptDown.y) > GetSystemMetrics(SM_CYDRAG))
         g_v.iDownLink = -1;           // a drag, not a link click
      MDPOS pos;
      if (Viewer_HitPos(x, chCLAMP(y, 0, g_v.cyClient - 1), &pos))
         Viewer_ExtendSelection(&pos);
      return;
   }
   if (FindBar_OnMouseMove(x, y)) {
      Viewer_UpdateHover(-1, -1);
      return;
   }
   Viewer_UpdateHover(x, y);
}


static void Viewer_OnLButtonDown(HWND hwnd, BOOL fDoubleClick, int x, int y,
   UINT keyFlags) {

   UNREFERENCED_PARAMETER(fDoubleClick);
   if (FindBar_OnLButtonDown(x, y))
      return;
   SetFocus(hwnd);

   if (Viewer_InThumbZone(x)) {
      RECT rc;
      Viewer_ThumbRect(&rc);
      if (y < rc.top || y >= rc.bottom) {
         g_v.dyThumbGrab = (rc.bottom - rc.top) / 2;
         Viewer_DragThumb(y);
      } else {
         g_v.dyThumbGrab = y - rc.top;
      }
      g_v.fThumbDrag = TRUE;
      SetCapture(hwnd);
      Viewer_StartAnim();
      return;
   }

   // Click counting: 1 = characters, 2 = word, 3 = paragraph (or table
   // cell), 4 = table
   DWORD dwNow = (DWORD) GetMessageTime();
   if (dwNow - g_v.dwLastClick <= GetDoubleClickTime() &&
      abs(x - g_v.ptLastClick.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
      abs(y - g_v.ptLastClick.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2)
      g_v.cClicks = g_v.cClicks % 4 + 1;
   else
      g_v.cClicks = 1;
   g_v.dwLastClick = dwNow;
   g_v.ptLastClick.x = x;
   g_v.ptLastClick.y = y;
   g_v.ptDown = g_v.ptLastClick;

   BOOL fShift = (keyFlags & MK_SHIFT) && g_v.fHasAnchor;
   g_v.iDownLink = -1;
   if (g_v.cClicks == 1 && !fShift && g_v.lay.pItems != NULL)
      g_v.iDownLink = MdLayout_HitLink(&g_v.lay, DocX(x), DocY(y));

   MDPOS pos;
   if (!Viewer_HitPos(x, y, &pos))
      return;
   if (fShift) {
      g_v.nSelMode = 1;
      Viewer_ExtendSelection(&pos);
   } else {
      g_v.nSelMode = g_v.cClicks;
      Viewer_UnitRange(g_v.nSelMode, &pos, &g_v.posAnchor0, &g_v.posAnchor1);
      g_v.selStart = g_v.posAnchor0;
      g_v.selEnd = g_v.posAnchor1;
      g_v.fHasAnchor = TRUE;
   }
   g_v.fSelecting = TRUE;
   SetCapture(hwnd);
   SetTimer(hwnd, TIMER_DRAG, 30, NULL);
   if (g_v.iHoverLink >= 0) {
      g_v.iHoverLink = -1;
   }
   Invalidate();
}


static void Viewer_OnLButtonUp(HWND hwnd, int x, int y, UINT keyFlags) {

   if (FindBar_OnLButtonUp(x, y))
      return;
   if (g_v.fThumbDrag) {
      g_v.fThumbDrag = FALSE;
      ReleaseCapture();
      Viewer_ShowThumb();
      Viewer_UpdateHover(x, y);
      return;
   }
   if (!g_v.fSelecting)
      return;

   g_v.fSelecting = FALSE;
   KillTimer(hwnd, TIMER_DRAG);
   ReleaseCapture();
   int iLink = g_v.iDownLink;
   g_v.iDownLink = -1;
   if (iLink >= 0 && g_v.lay.pItems != NULL &&
      MdLayout_HitLink(&g_v.lay, DocX(x), DocY(y)) == iLink) {
      Viewer_ClearSelection();
      Viewer_FollowLink(hwnd, iLink, (keyFlags & MK_CONTROL) != 0);
   }
   Viewer_UpdateHover(x, y);
}


static void Viewer_OnCaptureChanged(void) {

   if (g_v.fSelecting) {
      g_v.fSelecting = FALSE;
      KillTimer(g_v.hwnd, TIMER_DRAG);
   }
   g_v.fThumbDrag = FALSE;
}


static BOOL Viewer_OnSetCursor(HWND hwnd, HWND hwndCursor, UINT codeHitTest,
   UINT msg) {

   if (codeHitTest != HTCLIENT)
      return(FORWARD_WM_SETCURSOR(hwnd, hwndCursor, codeHitTest, msg,
         DefWindowProcW));
   if (hwndCursor != hwnd)
      return(FALSE);                   // the find box sets its own

   POINT pt;
   GetCursorPos(&pt);
   ScreenToClient(hwnd, &pt);
   PCWSTR pszCursor = IDC_ARROW;
   if (g_v.fThumbDrag || Viewer_InThumbZone(pt.x) ||
      (!g_v.fSelecting && FindBar_HitTest(pt.x, pt.y)))
      pszCursor = IDC_ARROW;
   else if (g_v.fSelecting)
      pszCursor = IDC_IBEAM;
   else if (g_v.lay.pItems != NULL &&
      MdLayout_HitLink(&g_v.lay, DocX(pt.x), DocY(pt.y)) >= 0)
      pszCursor = IDC_HAND;
   else if (g_v.lay.pItems != NULL &&
      MdLayout_IsOverText(&g_v.lay, DocX(pt.x), DocY(pt.y)))
      pszCursor = IDC_IBEAM;
   SetCursor(LoadCursorW(NULL, pszCursor));
   return(TRUE);
}


static void Viewer_OpenDialog(HWND hwnd) {

   WCHAR szFile[MAX_PATH] = L"";
   OPENFILENAMEW ofn = { sizeof(ofn) };
   ofn.hwndOwner = hwnd;
   ofn.lpstrFilter = L"Markdown files\0*.md;*.markdown;*.mdown;*.mkd;*.mkdn\0"
      L"All files\0*.*\0";
   ofn.lpstrFile = szFile;
   ofn.nMaxFile = chDIMOF(szFile);
   ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
   if (GetOpenFileNameW(&ofn))
      Viewer_Open(szFile, NULL, TRUE);
}


static void Viewer_Print(HWND hwnd) {

   if (g_v.pdoc == NULL || g_v.fPrinting)
      return;
   g_v.fPrinting = TRUE;
   Print_Show(hwnd, g_v.pdoc, (g_v.szPath[0] != 0) ?
      PathFindFileNameW(g_v.szPath) : APP_NAME);
   g_v.fPrinting = FALSE;
}


// Right button, Shift+F10 or the menu key: the keyboard commands, with their
// keys (WM_COMMAND IDM_CTX_*). FALSE: not over the document (DefWindowProc).
static BOOL Viewer_OnContextMenu(HWND hwnd, LPARAM lParam) {

   POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
   RECT rc;
   GetClientRect(hwnd, &rc);
   if (lParam == (LPARAM) -1) {           // keyboard: at the mouse, if inside
      GetCursorPos(&pt);
      ScreenToClient(hwnd, &pt);
      if (!PtInRect(&rc, pt)) {
         pt.x = Em(1.0);
         pt.y = Em(1.0);
      }
      ClientToScreen(hwnd, &pt);
   } else {
      POINT ptClient = pt;
      ScreenToClient(hwnd, &ptClient);
      if (!PtInRect(&rc, ptClient))
         return(FALSE);
      if (FindBar_HitTest(ptClient.x, ptClient.y))
         return(TRUE);
   }

   BOOL fIt = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN);
   UINT uDoc = MF_STRING | ((g_v.pdoc == NULL) ? MF_GRAYED : 0);
   int iZoomMax = (int) chDIMOF(s_anZoom) - 1;

   HMENU hmenuZoom = CreatePopupMenu();
   AppendMenuW(hmenuZoom, MF_STRING | ((g_v.iZoom >= iZoomMax) ? MF_GRAYED : 0),
      IDM_CTX_ZOOMIN, fIt ? L"Aumenta\tCtrl++" : L"Increase\tCtrl++");
   AppendMenuW(hmenuZoom, MF_STRING | ((g_v.iZoom <= 0) ? MF_GRAYED : 0),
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
      hwnd, NULL);
   DestroyMenu(hmenu);                     // and its Zoom submenu
   return(TRUE);
}


static void Viewer_OnKey(HWND hwnd, UINT vk, BOOL fDown, int cRepeat,
   UINT flags) {

   UNREFERENCED_PARAMETER(fDown);
   UNREFERENCED_PARAMETER(cRepeat);
   UNREFERENCED_PARAMETER(flags);
   BOOL fCtrl = (GetKeyState(VK_CONTROL) < 0);
   BOOL fShift = (GetKeyState(VK_SHIFT) < 0);

   switch (vk) {
   case VK_UP:     Viewer_ScrollBy(-LineStep() * 1.3); break;
   case VK_DOWN:   Viewer_ScrollBy(LineStep() * 1.3);  break;
   case VK_PRIOR:  Viewer_ScrollBy(-PageStep());       break;
   case VK_NEXT:   Viewer_ScrollBy(PageStep());        break;
   case VK_SPACE:  Viewer_ScrollBy(fShift ? -PageStep() : PageStep()); break;
   case VK_HOME:   Viewer_ScrollTo(0, TRUE);           break;
   case VK_END:    Viewer_ScrollTo(ScrollMax(), TRUE); break;
   case VK_BACK:   Viewer_GoHistory(TRUE);             break;
   case VK_F5:     Viewer_Reload();                    break;
   case VK_F3:     Viewer_FindStep(fShift ? -1 : 1);   break;

   case VK_ESCAPE:                     // never closes the window: Alt+F4 does
      if (FindBar_IsVisible())
         Viewer_FindClose();
      else if (HasSelection())
         Viewer_ClearSelection();
      break;

   case 'F':
      if (fCtrl) Viewer_FindOpen();
      break;

   case 'A':
      if (fCtrl) Viewer_SelectAll();
      break;

   case 'C':
      if (fCtrl) Viewer_CopyOrAll(fShift);
      break;

   case VK_INSERT:
      if (fCtrl) Viewer_CopyOrAll(FALSE);
      break;

   case 'O':
      if (fCtrl) Viewer_OpenDialog(hwnd);
      break;

   case 'P':
      if (fCtrl) Viewer_Print(hwnd);
      break;

   case 'T':
      if (fCtrl) Viewer_ToggleTheme();
      break;

   case '0':
   case VK_NUMPAD0:
      if (fCtrl) Viewer_SetZoom(ZOOM_DEFAULT, 0);
      break;

   case VK_OEM_PLUS:
   case VK_ADD:
      if (fCtrl) Viewer_SetZoom(g_v.iZoom + 1, 0);
      break;

   case VK_OEM_MINUS:
   case VK_SUBTRACT:
      if (fCtrl) Viewer_SetZoom(g_v.iZoom - 1, 0);
      break;
   }
}


static void Viewer_OnSysKey(HWND hwnd, UINT vk, BOOL fDown, int cRepeat,
   UINT flags) {

   UNREFERENCED_PARAMETER(fDown);
   if (vk == VK_LEFT) {
      Viewer_GoHistory(TRUE);
   } else if (vk == VK_RIGHT) {
      Viewer_GoHistory(FALSE);
   } else {
      FORWARD_WM_SYSKEYDOWN(hwnd, vk, cRepeat, flags, DefWindowProcW);
   }
}


static void Viewer_OnSysCommand(HWND hwnd, UINT cmd, int x, int y) {

   if ((cmd & 0xFFF0) == IDM_ABOUT) {
      About_Show(hwnd, &g_v.ctx);
   } else {
      FORWARD_WM_SYSCOMMAND(hwnd, cmd, x, y, DefWindowProcW);
   }
}


static void Viewer_OnDropFiles(HWND hwnd, HDROP hdrop) {

   WCHAR sz[MAX_PATH];
   if (DragQueryFileW(hdrop, 0, sz, chDIMOF(sz)) > 0)
      Viewer_Open(sz, NULL, TRUE);
   DragFinish(hdrop);
   SetForegroundWindow(hwnd);
}


static void Viewer_OnGetMinMaxInfo(HWND hwnd, LPMINMAXINFO pmmi) {

   UNREFERENCED_PARAMETER(hwnd);
   pmmi->ptMinTrackSize.x = Dpi(320);
   pmmi->ptMinTrackSize.y = Dpi(200);
}


static void Viewer_OnSettingChange(HWND hwnd, PCWSTR pszSection) {

   UNREFERENCED_PARAMETER(hwnd);
   if (g_v.nTheme == 0 && pszSection != NULL &&
      lstrcmpiW(pszSection, L"ImmersiveColorSet") == 0)
      Viewer_ApplyTheme();
}


///////////////////////////////////////////////////////////////////////////////


static LRESULT WINAPI Viewer_WndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
   LPARAM lParam) {

   switch (uMsg) {
      HANDLE_MSG(hwnd, WM_CREATE,        Viewer_OnCreate);
      HANDLE_MSG(hwnd, WM_DESTROY,       Viewer_OnDestroy);
      HANDLE_MSG(hwnd, WM_SIZE,          Viewer_OnSize);
      HANDLE_MSG(hwnd, WM_ERASEBKGND,    Viewer_OnEraseBkgnd);
      HANDLE_MSG(hwnd, WM_PAINT,         Viewer_OnPaint);
      HANDLE_MSG(hwnd, WM_TIMER,         Viewer_OnTimer);
      HANDLE_MSG(hwnd, WM_MOUSEWHEEL,    Viewer_OnMouseWheel);
      HANDLE_MSG(hwnd, WM_MOUSEMOVE,     Viewer_OnMouseMove);
      HANDLE_MSG(hwnd, WM_LBUTTONDOWN,   Viewer_OnLButtonDown);
      HANDLE_MSG(hwnd, WM_LBUTTONUP,     Viewer_OnLButtonUp);
      HANDLE_MSG(hwnd, WM_SETCURSOR,     Viewer_OnSetCursor);
      HANDLE_MSG(hwnd, WM_KEYDOWN,       Viewer_OnKey);
      HANDLE_MSG(hwnd, WM_SYSKEYDOWN,    Viewer_OnSysKey);
      HANDLE_MSG(hwnd, WM_SYSCOMMAND,    Viewer_OnSysCommand);
      HANDLE_MSG(hwnd, WM_GETMINMAXINFO, Viewer_OnGetMinMaxInfo);
      HANDLE_MSG(hwnd, WM_WININICHANGE,  Viewer_OnSettingChange);

   case WM_DROPFILES:
      Viewer_OnDropFiles(hwnd, (HDROP) wParam);
      return(0);

   case WM_CAPTURECHANGED:
      Viewer_OnCaptureChanged();
      FindBar_OnCaptureLost();
      return(0);

   case WM_MOUSELEAVE:
      g_v.fTrackLeave = FALSE;
      Viewer_UpdateHover(-1, -1);
      FindBar_OnMouseMove(-1, -1);
      return(0);

   case WM_COMMAND:
      if (LOWORD(wParam) == IDC_FINDEDIT && HIWORD(wParam) == EN_CHANGE) {
         Viewer_FindRun(FALSE, TRUE);
         return(0);
      }
      if (HIWORD(wParam) == 0 && lParam == 0) {      // context menu
         switch (LOWORD(wParam)) {
         case IDM_CTX_SELECTALL: Viewer_SelectAll();              return(0);
         case IDM_CTX_COPY:      Viewer_CopyOrAll(FALSE);         return(0);
         case IDM_CTX_COPYMD:    Viewer_CopyOrAll(TRUE);          return(0);
         case IDM_CTX_FIND:      Viewer_FindOpen();               return(0);
         case IDM_CTX_PRINT:     Viewer_Print(hwnd);              return(0);
         case IDM_CTX_RELOAD:    Viewer_Reload();                 return(0);
         case IDM_CTX_ZOOMIN:    Viewer_SetZoom(g_v.iZoom + 1, 0); return(0);
         case IDM_CTX_ZOOMOUT:   Viewer_SetZoom(g_v.iZoom - 1, 0); return(0);
         case IDM_CTX_ZOOMRESET: Viewer_SetZoom(ZOOM_DEFAULT, 0); return(0);
         case IDM_CTX_THEME:     Viewer_ToggleTheme();            return(0);
         }
      }
      break;

   case WM_CONTEXTMENU:
      if ((HWND) wParam == hwnd && Viewer_OnContextMenu(hwnd, lParam))
         return(0);
      break;

   case WM_CTLCOLOREDIT:
      if ((HWND) lParam == FindBar_Edit())
         return((LRESULT) FindBar_CtlColor((HDC) wParam, &g_v.ctx));
      break;

   case WM_APP_FIND:
      switch (wParam) {
      case FINDCMD_NEXT:  Viewer_FindStep(1);  break;
      case FINDCMD_PREV:  Viewer_FindStep(-1); break;
      case FINDCMD_CLOSE: Viewer_FindClose();  break;
      }
      return(0);

   case WM_DPICHANGED:
      Viewer_OnDpiChanged(hwnd, HIWORD(wParam), (const RECT*) lParam);
      return(0);

   case WM_APPCOMMAND:
      switch (GET_APPCOMMAND_LPARAM(lParam)) {
      case APPCOMMAND_BROWSER_BACKWARD: Viewer_GoHistory(TRUE);  return(TRUE);
      case APPCOMMAND_BROWSER_FORWARD:  Viewer_GoHistory(FALSE); return(TRUE);
      case APPCOMMAND_BROWSER_REFRESH:  Viewer_Reload();         return(TRUE);
      }
      break;
   }
   return(DefWindowProcW(hwnd, uMsg, wParam, lParam));
}


///////////////////////////////////////////////////////////////////////////////


int WINAPI wWinMain(HINSTANCE hinstExe, HINSTANCE hinstPrev, PWSTR pszCmdLine,
   int nShowCmd) {

   UNREFERENCED_PARAMETER(hinstPrev);
   UNREFERENCED_PARAMETER(pszCmdLine);
   UNREFERENCED_PARAMETER(nShowCmd);
   g_hinst = hinstExe;
   HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);

   int argc = 0;
   PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
   PCWSTR pszFile = NULL;
   BOOL fRegister = FALSE, fUnregister = FALSE;
   for (int i = 1; argv != NULL && i < argc; i++) {
      if (lstrcmpiW(argv[i], L"/register") == 0 ||
         lstrcmpiW(argv[i], L"-register") == 0)
         fRegister = TRUE;
      else if (lstrcmpiW(argv[i], L"/unregister") == 0 ||
         lstrcmpiW(argv[i], L"-unregister") == 0)
         fUnregister = TRUE;
      else if (pszFile == NULL)
         pszFile = argv[i];
   }

   if (fUnregister || fRegister) {
      if (fUnregister) {
         MdAssoc_Unregister();
         MessageBoxW(NULL, L"Markdown files no longer open with MD Viewer.\n"
            L"You can now delete MDViewer.exe.", APP_NAME,
            MB_OK | MB_ICONINFORMATION);
      } else {
         MdAssoc_Register();
      }
      LocalFree(argv);
      return(0);
   }

   CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

   // Started by hand: (re)register; the welcome page tells how to make MD
   // Viewer the default if Windows still sends .md files elsewhere. Started
   // from a file: only follow a moved executable.
   if (pszFile == NULL) {
      MdAssoc_Register();
   } else if (MdAssoc_IsRegistered() && !MdAssoc_IsCurrent()) {
      MdAssoc_Register();
   }

   WNDCLASSEXW wc = { sizeof(wc) };
   wc.lpfnWndProc = Viewer_WndProc;
   wc.hInstance = hinstExe;
   wc.hIcon = LoadIconW(hinstExe, MAKEINTRESOURCEW(IDI_MDVIEWER));
   wc.hIconSm = (HICON) LoadImageW(hinstExe, MAKEINTRESOURCEW(IDI_MDVIEWER),
      IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
      LR_DEFAULTCOLOR);
   wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
   wc.lpszClassName = WNDCLASS_NAME;
   RegisterClassExW(&wc);

   g_v.iZoom = ZOOM_DEFAULT;
   DWORD dwZoom = GetSettingDword(L"Zoom", 100);
   for (int i = 0; i < chDIMOF(s_anZoom); i++) {
      if (s_anZoom[i] == (int) dwZoom)
         g_v.iZoom = i;
   }
   g_v.nTheme = (int) chMIN(GetSettingDword(L"Theme", 0), 2);

   HWND hwnd = CreateWindowExW(0, WNDCLASS_NAME, APP_NAME,
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
      CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL,
      hinstExe, NULL);
   if (hwnd == NULL) {
      CoUninitialize();
      LocalFree(argv);
      return(1);
   }

   int nShow = Viewer_PlaceWindow(hwnd);
   if (pszFile != NULL) {
      // A big file takes seconds: the window shows up first, so that the
      // double click visibly did something
      WIN32_FILE_ATTRIBUTE_DATA fad;
      if (GetFileAttributesExW(pszFile, GetFileExInfoStandard, &fad) &&
         (fad.nFileSizeHigh != 0 || fad.nFileSizeLow > 1024 * 1024)) {
         ShowWindow(hwnd, nShow);
         UpdateWindow(hwnd);
      }
      Viewer_Open(pszFile, NULL, FALSE);
   } else
      Viewer_Load(L"");
   ShowWindow(hwnd, nShow);
   UpdateWindow(hwnd);

   MSG msg;
   while (GetMessageW(&msg, NULL, 0, 0)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
   }

   CoUninitialize();
   LocalFree(argv);
   return((int) msg.wParam);
}


//////////////////////////////// End of File //////////////////////////////////
