/******************************************************************************
Module:  About.c
Notices: MD Viewer
Purpose: "About MD Viewer" box: a banner with the icon and the program name,
         then version, copyright (the author's name links to the GitHub
         repository), license (MIT), a short description and the
         Windows version and licensee, like the Windows 10 accessories. It is
         painted with the viewer's own palette, so it follows the light/dark
         theme.
         The text is English; only the system menu item follows the Windows
         display language.
******************************************************************************/


#include "About.h"
#include <shellapi.h>
#include <strsafe.h>
#include <uxtheme.h>
#include "DarkMode.h"
#include "Resource.h"


///////////////////////////////////////////////////////////////////////////////


#define APP_NAME      L"MD Viewer"
#define APP_VERSION   L"1.0"
#define APP_URL       L"https://github.com/Algia71/mdviewer"
#define REG_WINNT     L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"


typedef struct {
   PCWSTR pszCaption;
   PCWSTR pszVersion;         // %s = version
   PCWSTR pszCopyBefore;      // the copyright line: the author's name links
   PCWSTR pszAuthor;          //   to the repository (APP_URL)
   PCWSTR pszCopyAfter;
   PCWSTR pszDescription;
   PCWSTR pszWindows;         // %s = display version, %s = build
   PCWSTR pszLicensed;
} ABOUTSTRINGS;

static const ABOUTSTRINGS s_as = {
   L"About " APP_NAME,
   L"Version %s",
   L"© 2026 ",                // "© 2026 Alessandro Giancane. MIT License.",
   L"Alessandro Giancane",    //   as in nnotepad
   L". MIT License.",
   APP_NAME L" is a simple, elegant and compact viewer for Markdown files, "
   L"designed by Alessandro Giancane and written in C by Claude. The "
   L"interface follows the Windows light or dark theme; Ctrl+T switches it.",
   L"Microsoft Windows Version %s (OS Build %s)",
   L"Windows is licensed to:"
};


typedef struct {
   const MDCONTEXT*    pctx;
   const ABOUTSTRINGS* pas;
   HFONT  hfontTitle;
   HFONT  hfontText;
   HFONT  hfontLinkHot;       // underlined, under the mouse
   HICON  hicon;
   HBRUSH hbrBack;
   int    cxIcon;
   int    cyBanner;
   int    cxMargin;
   int    cxIndent;
   int    yText;
   int    cyLine;
   int    cyDesc;
   int    cxClient;
   RECT   rcLink;             // the author's name
   BOOL   fLinkHot;
   BOOL   fLinkDown;
   BOOL   fTrackLeave;
   WCHAR  szVersion[64];
   WCHAR  szWindows[128];
   WCHAR  szOwner[128];
   WCHAR  szOrg[128];
} ABOUTDATA, *PABOUTDATA;


///////////////////////////////////////////////////////////////////////////////


// The menu item sits among the Windows system menu items, so it speaks the
// Windows display language; the box itself is English, like the viewer
PCWSTR About_MenuText(void) {

   return((PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN)
      ? L"Informazioni su..." : L"About...");
}


static void ReadWinNT(PCWSTR pszValue, PWSTR psz, DWORD cch) {

   DWORD cb = cch * sizeof(WCHAR);
   if (RegGetValueW(HKEY_LOCAL_MACHINE, REG_WINNT, pszValue, RRF_RT_REG_SZ,
      NULL, psz, &cb) != ERROR_SUCCESS)
      psz[0] = 0;
}


static void About_ReadInfo(PABOUTDATA pad) {

   WCHAR szDisplay[32], szBuild[32];
   ReadWinNT(L"DisplayVersion", szDisplay, chDIMOF(szDisplay));
   if (szDisplay[0] == 0)
      ReadWinNT(L"ReleaseId", szDisplay, chDIMOF(szDisplay));
   ReadWinNT(L"CurrentBuild", szBuild, chDIMOF(szBuild));
   if (szBuild[0] == 0)
      ReadWinNT(L"CurrentBuildNumber", szBuild, chDIMOF(szBuild));

   DWORD dwUbr = 0, cb = sizeof(dwUbr);
   if (RegGetValueW(HKEY_LOCAL_MACHINE, REG_WINNT, L"UBR", RRF_RT_REG_DWORD,
      NULL, &dwUbr, &cb) == ERROR_SUCCESS) {
      size_t cch = wcslen(szBuild);
      StringCchPrintfW(szBuild + cch, chDIMOF(szBuild) - cch, L".%lu", dwUbr);
   }

   StringCchPrintfW(pad->szVersion, chDIMOF(pad->szVersion),
      pad->pas->pszVersion, APP_VERSION);
   StringCchPrintfW(pad->szWindows, chDIMOF(pad->szWindows),
      pad->pas->pszWindows, szDisplay, szBuild);

   ReadWinNT(L"RegisteredOwner", pad->szOwner, chDIMOF(pad->szOwner));
   ReadWinNT(L"RegisteredOrganization", pad->szOrg, chDIMOF(pad->szOrg));
   if (pad->szOwner[0] == 0) {
      DWORD cch = chDIMOF(pad->szOwner);
      if (!GetUserNameW(pad->szOwner, &cch))
         pad->szOwner[0] = 0;
   }
}


///////////////////////////////////////////////////////////////////////////////


static void About_FreeGdi(PABOUTDATA pad) {

   if (pad->hfontTitle != NULL) DeleteObject(pad->hfontTitle);
   if (pad->hfontText  != NULL) DeleteObject(pad->hfontText);
   if (pad->hfontLinkHot != NULL) DeleteObject(pad->hfontLinkHot);
   if (pad->hicon      != NULL) DestroyIcon(pad->hicon);
   pad->hfontTitle = pad->hfontText = pad->hfontLinkHot = NULL;
   pad->hicon = NULL;
}


// Sizes the client area and centers the box over its owner (inside the
// owner's monitor work area)
static void About_SizeClient(HWND hwnd, int cx, int cy) {

   RECT rc = { 0, 0, cx, cy };
   AdjustWindowRectExForDpi(&rc, GetWindowStyle(hwnd), FALSE,
      GetWindowExStyle(hwnd), GetDpiForWindow(hwnd));
   cx = rc.right - rc.left;
   cy = rc.bottom - rc.top;

   HWND hwndOwner = GetWindow(hwnd, GW_OWNER);
   RECT rcOwner;
   GetWindowRect((hwndOwner != NULL) ? hwndOwner : hwnd, &rcOwner);
   MONITORINFO mi = { sizeof(mi) };
   GetMonitorInfoW(MonitorFromRect(&rcOwner, MONITOR_DEFAULTTONEAREST), &mi);

   int x = (rcOwner.left + rcOwner.right - cx) / 2;
   int y = (rcOwner.top + rcOwner.bottom - cy) / 2;
   x = chMAX(mi.rcWork.left, chMIN(x, mi.rcWork.right - cx));
   y = chMAX(mi.rcWork.top, chMIN(y, mi.rcWork.bottom - cy));
   SetWindowPos(hwnd, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}


static void About_Layout(HWND hwnd, PABOUTDATA pad) {

   int nDpi = (int) GetDpiForWindow(hwnd);
   About_FreeGdi(pad);

   NONCLIENTMETRICSW ncm = { sizeof(ncm) };
   SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0,
      (UINT) nDpi);
   pad->hfontText = CreateFontIndirectW(&ncm.lfMessageFont);
   LOGFONTW lf = ncm.lfMessageFont;
   lf.lfUnderline = TRUE;
   pad->hfontLinkHot = CreateFontIndirectW(&lf);
   lf.lfUnderline = FALSE;
   lf.lfHeight = -MulDiv(30, nDpi, 72);
   lf.lfWeight = FW_LIGHT;
   StringCchCopyW(lf.lfFaceName, chDIMOF(lf.lfFaceName), L"Segoe UI Light");
   pad->hfontTitle = CreateFontIndirectW(&lf);

   pad->cxIcon = MulDiv(64, nDpi, 96);
   LoadIconWithScaleDown(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_MDVIEWER),
      pad->cxIcon, pad->cxIcon, &pad->hicon);

   pad->cxClient = MulDiv(456, nDpi, 96);
   pad->cxMargin = MulDiv(12, nDpi, 96);
   pad->cxIndent = MulDiv(48, nDpi, 96);
   pad->cyBanner = MulDiv(104, nDpi, 96);
   pad->yText    = pad->cyBanner + MulDiv(18, nDpi, 96);

   HDC hdc = GetDC(hwnd);
   HGDIOBJ hfontOld = SelectObject(hdc, pad->hfontText);
   TEXTMETRICW tm;
   GetTextMetricsW(hdc, &tm);
   pad->cyLine = tm.tmHeight + tm.tmExternalLeading;
   RECT rc = { 0, 0, pad->cxClient - pad->cxIndent - 2 * pad->cxMargin, 0 };
   DrawTextW(hdc, pad->pas->pszDescription, -1, &rc,
      DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
   pad->cyDesc = rc.bottom - rc.top;

   // The author's name, on the third line (after name and version)
   SIZE sizeBefore, sizeAuthor;
   GetTextExtentPoint32W(hdc, pad->pas->pszCopyBefore,
      lstrlenW(pad->pas->pszCopyBefore), &sizeBefore);
   GetTextExtentPoint32W(hdc, pad->pas->pszAuthor,
      lstrlenW(pad->pas->pszAuthor), &sizeAuthor);
   pad->rcLink.left = pad->cxIndent + sizeBefore.cx;
   pad->rcLink.top = pad->yText + 2 * pad->cyLine;
   pad->rcLink.right = pad->rcLink.left + sizeAuthor.cx;
   pad->rcLink.bottom = pad->rcLink.top + pad->cyLine;
   SelectObject(hdc, hfontOld);
   ReleaseDC(hwnd, hdc);

   // name, version, copyright and license, blank, description, blank,
   // Windows, licensed to, owner [, organization]
   int nLines = 3 + 1 + 1 + 2 + 1 + ((pad->szOrg[0] != 0) ? 1 : 0);
   int yBottom = pad->yText + nLines * pad->cyLine + pad->cyDesc;
   int cxButton = MulDiv(75, nDpi, 96), cyButton = MulDiv(23, nDpi, 96);
   int yButton = yBottom + MulDiv(22, nDpi, 96);

   HWND hwndOk = GetDlgItem(hwnd, IDOK);
   SetWindowFont(hwndOk, pad->hfontText, FALSE);
   SetWindowPos(hwndOk, NULL, pad->cxClient - pad->cxMargin - cxButton,
      yButton, cxButton, cyButton, SWP_NOZORDER | SWP_NOACTIVATE);
   About_SizeClient(hwnd, pad->cxClient, yButton + cyButton + pad->cxMargin);
}


static void About_Paint(HWND hwnd, HDC hdcTarget, PABOUTDATA pad) {

   const MDCONTEXT* pctx = pad->pctx;
   int nDpi = (int) GetDpiForWindow(hwnd);
   RECT rcClient;
   GetClientRect(hwnd, &rcClient);

   HDC hdc;
   HPAINTBUFFER hpb = BeginBufferedPaint(hdcTarget, &rcClient,
      BPBF_COMPATIBLEBITMAP, NULL, &hdc);
   if (hpb == NULL)
      hdc = hdcTarget;

   FillRect(hdc, &rcClient, pad->hbrBack);
   SetBkMode(hdc, TRANSPARENT);

   // Banner: icon and program name
   int xIcon = MulDiv(40, nDpi, 96);
   if (pad->hicon != NULL)
      DrawIconEx(hdc, xIcon, (pad->cyBanner - pad->cxIcon) / 2, pad->hicon,
         pad->cxIcon, pad->cxIcon, 0, NULL, DI_NORMAL);
   HGDIOBJ hfontOld = SelectObject(hdc, pad->hfontTitle);
   SetTextColor(hdc, pctx->acr[MDC_LINK]);
   RECT rc = { xIcon + pad->cxIcon + MulDiv(16, nDpi, 96), 0,
      rcClient.right - pad->cxMargin, pad->cyBanner };
   DrawTextW(hdc, APP_NAME, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

   SetBkColor(hdc, pctx->acr[MDC_BORDER]);
   rc.left = pad->cxMargin; rc.right = rcClient.right - pad->cxMargin;
   rc.top = pad->cyBanner;  rc.bottom = rc.top + chMAX(1, MulDiv(1, nDpi, 96));
   ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &rc, NULL, 0, NULL);

   // Body
   SelectObject(hdc, pad->hfontText);
   SetTextColor(hdc, pctx->acr[MDC_TEXT]);
   int x = pad->cxIndent, y = pad->yText;
   int cx = rcClient.right - pad->cxIndent - 2 * pad->cxMargin;

#define ABOUT_LINE(psz)                                                    \
   do {                                                                    \
      SetRect(&rc, x, y, x + cx, y + pad->cyLine);                         \
      DrawTextW(hdc, (psz), -1, &rc,                                       \
         DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);                   \
      y += pad->cyLine;                                                    \
   } while (0)

   ABOUT_LINE(APP_NAME);
   ABOUT_LINE(pad->szVersion);

   // Copyright: the author's name is a link, underlined under the mouse
   rc = pad->rcLink;
   rc.left = x;
   DrawTextW(hdc, pad->pas->pszCopyBefore, -1, &rc,
      DT_SINGLELINE | DT_NOPREFIX);
   SetTextColor(hdc, pctx->acr[MDC_LINK]);
   if (pad->fLinkHot)
      SelectObject(hdc, pad->hfontLinkHot);
   rc = pad->rcLink;
   DrawTextW(hdc, pad->pas->pszAuthor, -1, &rc, DT_SINGLELINE | DT_NOPREFIX);
   SelectObject(hdc, pad->hfontText);
   SetTextColor(hdc, pctx->acr[MDC_TEXT]);
   SetRect(&rc, pad->rcLink.right, y, x + cx, y + pad->cyLine);
   DrawTextW(hdc, pad->pas->pszCopyAfter, -1, &rc,
      DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
   y += pad->cyLine;

   y += pad->cyLine;
   SetRect(&rc, x, y, x + cx, y + pad->cyDesc);
   DrawTextW(hdc, pad->pas->pszDescription, -1, &rc, DT_WORDBREAK | DT_NOPREFIX);
   y += pad->cyDesc + pad->cyLine;
   ABOUT_LINE(pad->szWindows);
   ABOUT_LINE(pad->pas->pszLicensed);
   x += MulDiv(16, nDpi, 96);
   ABOUT_LINE(pad->szOwner);
   if (pad->szOrg[0] != 0)
      ABOUT_LINE(pad->szOrg);

#undef ABOUT_LINE

   SelectObject(hdc, hfontOld);
   if (hpb != NULL)
      EndBufferedPaint(hpb, TRUE);
}


///////////////////////////////////////////////////////////////////////////////


static void About_SetLinkHot(HWND hwnd, PABOUTDATA pad, BOOL fHot) {

   if (fHot != pad->fLinkHot) {
      pad->fLinkHot = fHot;
      InvalidateRect(hwnd, &pad->rcLink, FALSE);
   }
}


static BOOL About_OnInitDialog(HWND hwnd, HWND hwndFocus, LPARAM lParam) {

   UNREFERENCED_PARAMETER(hwndFocus);
   PABOUTDATA pad = (PABOUTDATA) lParam;
   SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR) pad);

   BOOL fDark = pad->pctx->fDark;
   pad->hbrBack = CreateSolidBrush(pad->pctx->acr[MDC_BG]);
   DarkMode_SetWindow(hwnd, fDark);
   DarkMode_SetControl(GetDlgItem(hwnd, IDOK), fDark);

   SetWindowTextW(hwnd, pad->pas->pszCaption);
   About_ReadInfo(pad);
   About_Layout(hwnd, pad);
   SetFocus(GetDlgItem(hwnd, IDOK));
   return(FALSE);    // Focus already set
}


static INT_PTR WINAPI About_DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam,
   LPARAM lParam) {

   PABOUTDATA pad = (PABOUTDATA) GetWindowLongPtrW(hwnd, DWLP_USER);

   switch (uMsg) {
   case WM_INITDIALOG:
      return(SetDlgMsgResult(hwnd, uMsg,
         HANDLE_WM_INITDIALOG(hwnd, wParam, lParam, About_OnInitDialog)));

   case WM_ERASEBKGND:
      return(TRUE);

   case WM_PAINT:
      if (pad != NULL) {
         PAINTSTRUCT ps;
         HDC hdc = BeginPaint(hwnd, &ps);
         About_Paint(hwnd, hdc, pad);
         EndPaint(hwnd, &ps);
         return(TRUE);
      }
      break;

   case WM_CTLCOLORBTN:
      return((pad != NULL) ? (INT_PTR) pad->hbrBack : FALSE);

   // The author's name links to the repository
   case WM_SETCURSOR:
      if (pad != NULL && (HWND) wParam == hwnd && LOWORD(lParam) == HTCLIENT) {
         POINT pt;
         GetCursorPos(&pt);
         ScreenToClient(hwnd, &pt);
         if (PtInRect(&pad->rcLink, pt)) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return(SetDlgMsgResult(hwnd, uMsg, TRUE));
         }
      }
      break;

   case WM_MOUSEMOVE:
      if (pad != NULL) {
         POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
         About_SetLinkHot(hwnd, pad, PtInRect(&pad->rcLink, pt));
         if (!pad->fTrackLeave) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            pad->fTrackLeave = TrackMouseEvent(&tme);
         }
      }
      break;

   case WM_MOUSELEAVE:
      if (pad != NULL) {
         pad->fTrackLeave = FALSE;
         About_SetLinkHot(hwnd, pad, FALSE);
      }
      break;

   case WM_LBUTTONDOWN:
      if (pad != NULL) {
         POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
         pad->fLinkDown = PtInRect(&pad->rcLink, pt);
      }
      break;

   case WM_LBUTTONUP:
      if (pad != NULL) {
         POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
         if (pad->fLinkDown && PtInRect(&pad->rcLink, pt))
            ShellExecuteW(hwnd, NULL, APP_URL, NULL, NULL, SW_SHOWNORMAL);
         pad->fLinkDown = FALSE;
      }
      break;

   case WM_DPICHANGED:
      if (pad != NULL) {
         About_Layout(hwnd, pad);
         InvalidateRect(hwnd, NULL, TRUE);
      }
      return(TRUE);

   case WM_COMMAND:
      if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
         EndDialog(hwnd, IDOK);
         return(TRUE);
      }
      break;

   case WM_DESTROY:
      if (pad != NULL) {
         About_FreeGdi(pad);
         DeleteObject(pad->hbrBack);
         pad->hbrBack = NULL;
      }
      break;
   }
   return(FALSE);
}


void About_Show(HWND hwndOwner, const MDCONTEXT* pctx) {

   ABOUTDATA ad;
   ZeroMemory(&ad, sizeof(ad));
   ad.pctx = pctx;
   ad.pas = &s_as;
   DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_ABOUT),
      hwndOwner, About_DlgProc, (LPARAM) &ad);
}


//////////////////////////////// End of File //////////////////////////////////
