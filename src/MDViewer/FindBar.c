/******************************************************************************
Module:  FindBar.c
Notices: MD Viewer
Purpose: The find bar (see FindBar.h).

         Enter, F3              next match
         Shift+Enter, Shift+F3  previous match
         Esc                    close
         Ctrl+F, Ctrl+A         select the query
         Ctrl+Backspace         delete the previous word
******************************************************************************/


#include "FindBar.h"
#include <commctrl.h>
#include <strsafe.h>
#include "Gfx.h"


///////////////////////////////////////////////////////////////////////////////


#define BTN_NONE         0
#define BTN_PREV         1
#define BTN_NEXT         2
#define BTN_CLOSE        3
#define BTN_COUNT        4

#define GLYPH_SEARCH     L"\xE721"      // Segoe MDL2 Assets
#define GLYPH_UP         L"\xE70E"
#define GLYPH_DOWN       L"\xE70D"
#define GLYPH_CLOSE      L"\xE8BB"


typedef struct {
   HWND     hwndParent, hwndEdit;
   BOOL     fVisible;
   int      nDpi, cxClient;
   HFONT    hfontText, hfontGlyph, hfontGlyphSmall;
   int      cyText;
   RECT     rc;                         // the panel (client coordinates)
   RECT     rcIcon, rcEdit, rcCount, rcDivider;
   RECT     arcBtn[BTN_COUNT];
   int      iHot, iPressed;             // BTN_*
   int      iCurrent, cMatches;
   WCHAR    szCount[32];
   HBRUSH   hbrEdit;
   COLORREF crEdit;
} FINDBAR;

static FINDBAR s_fb;


///////////////////////////////////////////////////////////////////////////////


static int Dpi(int n) {

   return(MulDiv(n, s_fb.nDpi, 96));
}


static void Invalidate(void) {

   RECT rc = s_fb.rc;
   InflateRect(&rc, Dpi(4), Dpi(4));    // the shadow
   InvalidateRect(s_fb.hwndParent, &rc, FALSE);
}


static void Notify(int nCmd) {

   SendMessageW(s_fb.hwndParent, WM_APP_FIND, nCmd, 0);
}


static COLORREF PanelColor(const MDCONTEXT* pctx) {

   return(pctx->acr[pctx->fDark ? MDC_CODEBG : MDC_BG]);
}


static BOOL IsEnabled(int iBtn) {

   return(iBtn == BTN_CLOSE || s_fb.cMatches > 0);
}


static int HitButton(int x, int y) {

   POINT pt = { x, y };
   for (int b = BTN_PREV; b < BTN_COUNT; b++) {
      if (PtInRect(&s_fb.arcBtn[b], pt))
         return(b);
   }
   return(BTN_NONE);
}


///////////////////////////////////////////////////////////////////////////////
// The query box


static void Edit_DeleteWordBack(HWND hwnd) {

   DWORD dwStart = 0, dwEnd = 0;
   SendMessageW(hwnd, EM_GETSEL, (WPARAM) &dwStart, (LPARAM) &dwEnd);
   if (dwStart == dwEnd) {
      WCHAR sz[256];
      GetWindowTextW(hwnd, sz, chDIMOF(sz));
      int i = chMIN((int) dwStart, lstrlenW(sz));
      while (i > 0 && sz[i - 1] == L' ')
         i--;
      while (i > 0 && sz[i - 1] != L' ')
         i--;
      Edit_SetSel(hwnd, i, dwStart);
   }
   Edit_ReplaceSel(hwnd, L"");
}


static LRESULT CALLBACK Edit_SubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam,
   LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {

   UNREFERENCED_PARAMETER(dwRefData);
   switch (uMsg) {

   case WM_KEYDOWN: {
      BOOL fCtrl = (GetKeyState(VK_CONTROL) < 0);
      BOOL fShift = (GetKeyState(VK_SHIFT) < 0);
      switch (wParam) {
      case VK_RETURN:
      case VK_F3:
         Notify(fShift ? FINDCMD_PREV : FINDCMD_NEXT);
         return(0);

      case VK_ESCAPE:
         Notify(FINDCMD_CLOSE);
         return(0);

      case 'A':
      case 'F':
         if (fCtrl) {
            Edit_SetSel(hwnd, 0, -1);
            return(0);
         }
         break;

      // Viewer keys that mean nothing to the query box
      case VK_PRIOR:
      case VK_NEXT:
      case VK_F5:
         SendMessageW(s_fb.hwndParent, uMsg, wParam, lParam);
         return(0);

      case 'O': case 'P': case 'T': case '0': case VK_NUMPAD0:
      case VK_OEM_PLUS: case VK_ADD: case VK_OEM_MINUS: case VK_SUBTRACT:
         if (fCtrl) {
            SendMessageW(s_fb.hwndParent, uMsg, wParam, lParam);
            return(0);
         }
         break;
      }
      break;
   }

   case WM_SYSKEYDOWN:
      if (wParam == VK_LEFT || wParam == VK_RIGHT) {   // history
         SendMessageW(s_fb.hwndParent, uMsg, wParam, lParam);
         return(0);
      }
      break;

   case WM_CHAR:
      switch (wParam) {
      case L'\r': case L'\n': case L'\t': case 0x1B:   // no beeps
      case 0x01: case 0x06: case 0x0F: case 0x14: case 0x17:  // Ctrl+A F O T W
         return(0);
      case 0x7F:                                       // Ctrl+Backspace
         Edit_DeleteWordBack(hwnd);
         return(0);
      }
      break;

   case WM_SETFOCUS:
   case WM_KILLFOCUS:
      Invalidate();                    // the focus border
      break;

   case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, Edit_SubclassProc, uIdSubclass);
      break;
   }
   return(DefSubclassProc(hwnd, uMsg, wParam, lParam));
}


///////////////////////////////////////////////////////////////////////////////


BOOL FindBar_Create(HWND hwndParent) {

   s_fb.hwndParent = hwndParent;
   s_fb.iCurrent = -1;
   s_fb.hwndEdit = CreateWindowExW(0, WC_EDITW, L"",
      WS_CHILD | ES_LEFT | ES_AUTOHSCROLL, 0, 0, 0, 0, hwndParent,
      (HMENU) (INT_PTR) IDC_FINDEDIT, GetModuleHandleW(NULL), NULL);
   if (s_fb.hwndEdit == NULL)
      return(FALSE);
   SendMessageW(s_fb.hwndEdit, EM_SETCUEBANNER, TRUE, (LPARAM) L"Find");
   SendMessageW(s_fb.hwndEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
   Edit_LimitText(s_fb.hwndEdit, 255);
   SetWindowSubclass(s_fb.hwndEdit, Edit_SubclassProc, 1, 0);
   return(TRUE);
}


static void FindBar_FreeFonts(void) {

   if (s_fb.hfontText != NULL)       DeleteObject(s_fb.hfontText);
   if (s_fb.hfontGlyph != NULL)      DeleteObject(s_fb.hfontGlyph);
   if (s_fb.hfontGlyphSmall != NULL) DeleteObject(s_fb.hfontGlyphSmall);
   s_fb.hfontText = s_fb.hfontGlyph = s_fb.hfontGlyphSmall = NULL;
}


void FindBar_Destroy(void) {

   FindBar_FreeFonts();
   if (s_fb.hbrEdit != NULL)
      DeleteObject(s_fb.hbrEdit);
   s_fb.hbrEdit = NULL;
}


static HFONT MakeFont(int nPx, PCWSTR pszFace) {

   return(CreateFontW(-nPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_NATURAL_QUALITY, DEFAULT_PITCH, pszFace));
}


void FindBar_Layout(int cxClient, int nDpi) {

   if (s_fb.hwndEdit == NULL || cxClient <= 0)
      return;
   s_fb.cxClient = cxClient;

   HDC hdc = GetDC(s_fb.hwndParent);
   if (nDpi != s_fb.nDpi || s_fb.hfontText == NULL) {
      s_fb.nDpi = nDpi;
      FindBar_FreeFonts();
      s_fb.hfontText = MakeFont(Dpi(14), L"Segoe UI");
      s_fb.hfontGlyph = MakeFont(Dpi(12), L"Segoe MDL2 Assets");
      s_fb.hfontGlyphSmall = MakeFont(Dpi(10), L"Segoe MDL2 Assets");
      SetWindowFont(s_fb.hwndEdit, s_fb.hfontText, FALSE);
      HGDIOBJ hfontOld = SelectObject(hdc, s_fb.hfontText);
      TEXTMETRICW tm;
      GetTextMetricsW(hdc, &tm);
      s_fb.cyText = tm.tmHeight;
      SelectObject(hdc, hfontOld);
   }

   // Panel: top right, clear of the scroll thumb
   int cx = chMAX(chMIN(Dpi(360), cxClient - Dpi(40)), Dpi(220));
   int cy = Dpi(40);
   SetRect(&s_fb.rc, cxClient - Dpi(22) - cx, Dpi(10), cxClient - Dpi(22),
      Dpi(10) + cy);
   int top = s_fb.rc.top, bottom = s_fb.rc.bottom;

   int x = s_fb.rc.left + Dpi(12);
   SetRect(&s_fb.rcIcon, x, top, x + Dpi(16), bottom);
   x += Dpi(16) + Dpi(8);

   int cxBtn = Dpi(28), yBtn = top + (cy - cxBtn) / 2;
   int xr = s_fb.rc.right - Dpi(6);
   SetRect(&s_fb.arcBtn[BTN_CLOSE], xr - cxBtn, yBtn, xr, yBtn + cxBtn);
   xr -= cxBtn + Dpi(2);
   SetRect(&s_fb.arcBtn[BTN_NEXT], xr - cxBtn, yBtn, xr, yBtn + cxBtn);
   xr -= cxBtn;
   SetRect(&s_fb.arcBtn[BTN_PREV], xr - cxBtn, yBtn, xr, yBtn + cxBtn);
   xr -= cxBtn + Dpi(6);
   SetRect(&s_fb.rcDivider, xr - chMAX(1, Dpi(1)), top + Dpi(10), xr,
      bottom - Dpi(10));
   xr -= Dpi(1) + Dpi(8);

   SIZE size, sizeMin;
   HGDIOBJ hfontOld = SelectObject(hdc, s_fb.hfontText);
   GetTextExtentPoint32W(hdc, L"99/99", 5, &sizeMin);
   GetTextExtentPoint32W(hdc, s_fb.szCount, lstrlenW(s_fb.szCount), &size);
   SelectObject(hdc, hfontOld);
   ReleaseDC(s_fb.hwndParent, hdc);
   int cxCount = chMAX(size.cx, sizeMin.cx);
   SetRect(&s_fb.rcCount, xr - cxCount, top, xr, bottom);
   xr -= cxCount + Dpi(8);

   int yEdit = top + (cy - s_fb.cyText) / 2;
   SetRect(&s_fb.rcEdit, x, yEdit, chMAX(x, xr), yEdit + s_fb.cyText);
   SetWindowPos(s_fb.hwndEdit, NULL, s_fb.rcEdit.left, s_fb.rcEdit.top,
      s_fb.rcEdit.right - s_fb.rcEdit.left, s_fb.rcEdit.bottom - s_fb.rcEdit.top,
      SWP_NOZORDER | SWP_NOACTIVATE);
}


///////////////////////////////////////////////////////////////////////////////


void FindBar_Show(void) {

   if (s_fb.hwndEdit == NULL)
      return;
   if (!s_fb.fVisible) {
      s_fb.fVisible = TRUE;
      ShowWindow(s_fb.hwndEdit, SW_SHOWNA);
      Invalidate();
   }
   SetFocus(s_fb.hwndEdit);
   Edit_SetSel(s_fb.hwndEdit, 0, -1);
}


void FindBar_Hide(void) {

   if (!s_fb.fVisible)
      return;
   s_fb.fVisible = FALSE;
   s_fb.iHot = s_fb.iPressed = BTN_NONE;
   ShowWindow(s_fb.hwndEdit, SW_HIDE);
   Invalidate();
}


BOOL FindBar_IsVisible(void) {

   return(s_fb.fVisible);
}


HWND FindBar_Edit(void) {

   return(s_fb.hwndEdit);
}


void FindBar_GetQuery(PWSTR psz, int cch) {

   psz[0] = 0;
   if (s_fb.hwndEdit != NULL)
      GetWindowTextW(s_fb.hwndEdit, psz, cch);
}


void FindBar_SetResult(int iCurrent, int cMatches) {

   s_fb.iCurrent = iCurrent;
   s_fb.cMatches = cMatches;
   if (s_fb.hwndEdit == NULL || GetWindowTextLengthW(s_fb.hwndEdit) == 0)
      s_fb.szCount[0] = 0;
   else
      StringCchPrintfW(s_fb.szCount, chDIMOF(s_fb.szCount), L"%d/%d%s",
         (cMatches > 0) ? iCurrent + 1 : 0, cMatches,
         (cMatches >= MDFIND_MAX) ? L"+" : L"");
   if (s_fb.iHot != BTN_NONE && !IsEnabled(s_fb.iHot))
      s_fb.iHot = BTN_NONE;
   FindBar_Layout(s_fb.cxClient, s_fb.nDpi);
   Invalidate();
}


int FindBar_Bottom(void) {

   return(s_fb.fVisible ? s_fb.rc.bottom : 0);
}


///////////////////////////////////////////////////////////////////////////////


void FindBar_Paint(HDC hdc, const MDCONTEXT* pctx) {

   if (!s_fb.fVisible)
      return;

   int nRadius = Dpi(8);
   if (!pctx->fDark) {                  // a soft shadow lifts it off the page
      RECT rc = s_fb.rc;
      OffsetRect(&rc, 0, Dpi(2));
      InflateRect(&rc, Dpi(2), Dpi(2));
      Gfx_BlendRoundRect(hdc, &rc, nRadius + Dpi(2), RGB(0, 0, 0), 10, NULL,
         NULL, 0);
      InflateRect(&rc, -Dpi(1), -Dpi(1));
      Gfx_BlendRoundRect(hdc, &rc, nRadius + Dpi(1), RGB(0, 0, 0), 14, NULL,
         NULL, 0);
   }
   BOOL fFocus = (GetFocus() == s_fb.hwndEdit);
   Gfx_RoundPanel(hdc, &s_fb.rc, nRadius, PanelColor(pctx),
      pctx->acr[fFocus ? MDC_ACCENT : MDC_BORDER], chMAX(1, Dpi(1)));

   int nBkMode = SetBkMode(hdc, TRANSPARENT);
   UINT uAlign = SetTextAlign(hdc, TA_TOP | TA_LEFT);
   const UINT uFmt = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;

   HGDIOBJ hfontOld = SelectObject(hdc, s_fb.hfontGlyph);
   SetTextColor(hdc, pctx->acr[MDC_MUTED]);
   DrawTextW(hdc, GLYPH_SEARCH, 1, &s_fb.rcIcon, uFmt);

   SelectObject(hdc, s_fb.hfontText);
   DrawTextW(hdc, s_fb.szCount, -1, &s_fb.rcCount,
      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

   SetDCBrushColor(hdc, pctx->acr[MDC_BORDER]);
   FillRect(hdc, &s_fb.rcDivider, (HBRUSH) GetStockObject(DC_BRUSH));

   static const PCWSTR s_apszGlyph[BTN_COUNT] = {
      NULL, GLYPH_UP, GLYPH_DOWN, GLYPH_CLOSE
   };
   for (int b = BTN_PREV; b < BTN_COUNT; b++) {
      BOOL fEnabled = IsEnabled(b);
      BOOL fHot = fEnabled && s_fb.iHot == b;
      if (fHot)
         Gfx_BlendRoundRect(hdc, &s_fb.arcBtn[b], Dpi(4),
            pctx->acr[(s_fb.iPressed == b) ? MDC_BORDER : MDC_INLINECODEBG],
            255, NULL, NULL, 0);
      SelectObject(hdc, (b == BTN_CLOSE) ? s_fb.hfontGlyphSmall :
         s_fb.hfontGlyph);
      SetTextColor(hdc, pctx->acr[!fEnabled ? MDC_THUMB : fHot ? MDC_TEXT :
         MDC_MUTED]);
      DrawTextW(hdc, s_apszGlyph[b], 1, &s_fb.arcBtn[b], uFmt);
   }

   SelectObject(hdc, hfontOld);
   SetTextAlign(hdc, uAlign);
   SetBkMode(hdc, nBkMode);
}


HBRUSH FindBar_CtlColor(HDC hdc, const MDCONTEXT* pctx) {

   COLORREF cr = PanelColor(pctx);
   if (s_fb.hbrEdit == NULL || s_fb.crEdit != cr) {
      if (s_fb.hbrEdit != NULL)
         DeleteObject(s_fb.hbrEdit);
      s_fb.hbrEdit = CreateSolidBrush(cr);
      s_fb.crEdit = cr;
   }
   SetTextColor(hdc, pctx->acr[MDC_TEXT]);
   SetBkColor(hdc, cr);
   return(s_fb.hbrEdit);
}


///////////////////////////////////////////////////////////////////////////////
// Mouse


BOOL FindBar_HitTest(int x, int y) {

   POINT pt = { x, y };
   return(s_fb.fVisible && PtInRect(&s_fb.rc, pt));
}


BOOL FindBar_OnMouseMove(int x, int y) {

   if (!s_fb.fVisible)
      return(FALSE);
   BOOL fIn = FindBar_HitTest(x, y);
   int iHot = fIn ? HitButton(x, y) : BTN_NONE;
   if (iHot != BTN_NONE && !IsEnabled(iHot))
      iHot = BTN_NONE;
   if (s_fb.iPressed != BTN_NONE && iHot != s_fb.iPressed)
      iHot = BTN_NONE;
   if (iHot != s_fb.iHot) {
      s_fb.iHot = iHot;
      Invalidate();
   }
   return(fIn || s_fb.iPressed != BTN_NONE);
}


BOOL FindBar_OnLButtonDown(int x, int y) {

   if (!FindBar_HitTest(x, y))
      return(FALSE);
   int b = HitButton(x, y);
   if (b == BTN_NONE) {
      SetFocus(s_fb.hwndEdit);         // the panel stands for the query box
   } else if (IsEnabled(b)) {
      s_fb.iPressed = s_fb.iHot = b;
      SetCapture(s_fb.hwndParent);
      Invalidate();
   }
   return(TRUE);
}


BOOL FindBar_OnLButtonUp(int x, int y) {

   if (s_fb.iPressed == BTN_NONE)
      return(FALSE);
   int b = s_fb.iPressed;
   s_fb.iPressed = BTN_NONE;
   ReleaseCapture();
   FindBar_OnMouseMove(x, y);
   Invalidate();
   if (HitButton(x, y) == b)
      Notify((b == BTN_PREV) ? FINDCMD_PREV : (b == BTN_NEXT) ? FINDCMD_NEXT :
         FINDCMD_CLOSE);
   return(TRUE);
}


void FindBar_OnCaptureLost(void) {

   if (s_fb.iPressed != BTN_NONE) {
      s_fb.iPressed = BTN_NONE;
      Invalidate();
   }
}


//////////////////////////////// End of File //////////////////////////////////
