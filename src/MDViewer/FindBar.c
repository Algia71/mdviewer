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


#define GLYPH_SEARCH     L"\xE721"      // Segoe MDL2 Assets
#define GLYPH_UP         L"\xE70E"
#define GLYPH_DOWN       L"\xE70D"
#define GLYPH_CLOSE      L"\xE8BB"




///////////////////////////////////////////////////////////////////////////////


static int Dpi(PFINDBAR pfb, int n) {

   return(MulDiv(n, pfb->nDpi, 96));
}


static void Invalidate(PFINDBAR pfb) {

   RECT rc = pfb->rc;
   InflateRect(&rc, Dpi(pfb, 4), Dpi(pfb, 4));    // the shadow
   InvalidateRect(pfb->hwndParent, &rc, FALSE);
}


static void Notify(PFINDBAR pfb, int nCmd) {

   SendMessageW(pfb->hwndParent, WM_APP_FIND, nCmd, 0);
}


static COLORREF PanelColor(const MDCONTEXT* pctx) {

   return(pctx->acr[pctx->fDark ? MDC_CODEBG : MDC_BG]);
}


static BOOL IsEnabled(PFINDBAR pfb, int iBtn) {

   return(iBtn == FINDBTN_CLOSE || pfb->cMatches > 0);
}


static int HitButton(PFINDBAR pfb, int x, int y) {

   POINT pt = { x, y };
   for (int b = FINDBTN_PREV; b < FINDBTN_COUNT; b++) {
      if (PtInRect(&pfb->arcBtn[b], pt))
         return(b);
   }
   return(FINDBTN_NONE);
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

   PFINDBAR pfb = (PFINDBAR) dwRefData;
   switch (uMsg) {

   case WM_KEYDOWN: {
      BOOL fCtrl = (GetKeyState(VK_CONTROL) < 0);
      BOOL fShift = (GetKeyState(VK_SHIFT) < 0);
      switch (wParam) {
      case VK_RETURN:
      case VK_F3:
         Notify(pfb, fShift ? FINDCMD_PREV : FINDCMD_NEXT);
         return(0);

      case VK_ESCAPE:
         Notify(pfb, FINDCMD_CLOSE);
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
         SendMessageW(pfb->hwndParent, uMsg, wParam, lParam);
         return(0);

      case 'O': case 'P': case 'T': case '0': case VK_NUMPAD0:
      case VK_OEM_PLUS: case VK_ADD: case VK_OEM_MINUS: case VK_SUBTRACT:
         if (fCtrl) {
            SendMessageW(pfb->hwndParent, uMsg, wParam, lParam);
            return(0);
         }
         break;
      }
      break;
   }

   case WM_SYSKEYDOWN:
      if (wParam == VK_LEFT || wParam == VK_RIGHT) {   // history
         SendMessageW(pfb->hwndParent, uMsg, wParam, lParam);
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
      pfb->fEditFocus = TRUE;
      Invalidate(pfb);                 // the focus border
      break;

   case WM_KILLFOCUS:
      Invalidate(pfb);
      break;

   case WM_NCDESTROY:
      RemoveWindowSubclass(hwnd, Edit_SubclassProc, uIdSubclass);
      break;
   }
   return(DefSubclassProc(hwnd, uMsg, wParam, lParam));
}


///////////////////////////////////////////////////////////////////////////////


BOOL FindBar_Create(PFINDBAR pfb, HWND hwndParent) {

   pfb->hwndParent = hwndParent;
   pfb->iCurrent = -1;
   pfb->hwndEdit = CreateWindowExW(0, WC_EDITW, L"",
      WS_CHILD | ES_LEFT | ES_AUTOHSCROLL, 0, 0, 0, 0, hwndParent,
      (HMENU) (INT_PTR) IDC_FINDEDIT, GetModuleHandleW(NULL), NULL);
   if (pfb->hwndEdit == NULL)
      return(FALSE);
   SendMessageW(pfb->hwndEdit, EM_SETCUEBANNER, TRUE, (LPARAM) L"Find");
   SendMessageW(pfb->hwndEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
      0);
   Edit_LimitText(pfb->hwndEdit, 255);
   SetWindowSubclass(pfb->hwndEdit, Edit_SubclassProc, 1, (DWORD_PTR) pfb);
   return(TRUE);
}


static void FindBar_FreeFonts(PFINDBAR pfb) {

   if (pfb->hfontText != NULL)       DeleteObject(pfb->hfontText);
   if (pfb->hfontGlyph != NULL)      DeleteObject(pfb->hfontGlyph);
   if (pfb->hfontGlyphSmall != NULL) DeleteObject(pfb->hfontGlyphSmall);
   pfb->hfontText = pfb->hfontGlyph = pfb->hfontGlyphSmall = NULL;
}


void FindBar_Destroy(PFINDBAR pfb) {

   FindBar_FreeFonts(pfb);
   if (pfb->hbrEdit != NULL)
      DeleteObject(pfb->hbrEdit);
   pfb->hbrEdit = NULL;
}


static HFONT MakeFont(int nPx, PCWSTR pszFace) {

   return(CreateFontW(-nPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_NATURAL_QUALITY, DEFAULT_PITCH, pszFace));
}


void FindBar_Layout(PFINDBAR pfb, int cxClient, int nDpi) {

   if (pfb->hwndEdit == NULL || cxClient <= 0)
      return;
   pfb->cxClient = cxClient;

   HDC hdc = GetDC(pfb->hwndParent);
   if (nDpi != pfb->nDpi || pfb->hfontText == NULL) {
      pfb->nDpi = nDpi;
      FindBar_FreeFonts(pfb);
      pfb->hfontText = MakeFont(Dpi(pfb, 14), L"Segoe UI");
      pfb->hfontGlyph = MakeFont(Dpi(pfb, 12), L"Segoe MDL2 Assets");
      pfb->hfontGlyphSmall = MakeFont(Dpi(pfb, 10), L"Segoe MDL2 Assets");
      SetWindowFont(pfb->hwndEdit, pfb->hfontText, FALSE);
      HGDIOBJ hfontOld = SelectObject(hdc, pfb->hfontText);
      TEXTMETRICW tm;
      GetTextMetricsW(hdc, &tm);
      pfb->cyText = tm.tmHeight;
      SelectObject(hdc, hfontOld);
   }

   // Panel: top right, clear of the scroll thumb
   int cx = chMAX(chMIN(Dpi(pfb, 360), cxClient - Dpi(pfb, 40)), Dpi(pfb, 220));
   int cy = Dpi(pfb, 40);
   int xRight = cxClient - Dpi(pfb, 22), yTop = Dpi(pfb, 10);
   SetRect(&pfb->rc, xRight - cx, yTop, xRight, yTop + cy);
   int top = pfb->rc.top, bottom = pfb->rc.bottom;

   int x = pfb->rc.left + Dpi(pfb, 12);
   SetRect(&pfb->rcIcon, x, top, x + Dpi(pfb, 16), bottom);
   x += Dpi(pfb, 16) + Dpi(pfb, 8);

   int cxBtn = Dpi(pfb, 28), yBtn = top + (cy - cxBtn) / 2;
   int xr = pfb->rc.right - Dpi(pfb, 6);
   SetRect(&pfb->arcBtn[FINDBTN_CLOSE], xr - cxBtn, yBtn, xr, yBtn + cxBtn);
   xr -= cxBtn + Dpi(pfb, 2);
   SetRect(&pfb->arcBtn[FINDBTN_NEXT], xr - cxBtn, yBtn, xr, yBtn + cxBtn);
   xr -= cxBtn;
   SetRect(&pfb->arcBtn[FINDBTN_PREV], xr - cxBtn, yBtn, xr, yBtn + cxBtn);
   xr -= cxBtn + Dpi(pfb, 6);
   SetRect(&pfb->rcDivider, xr - chMAX(1, Dpi(pfb, 1)), top + Dpi(pfb, 10), xr,
      bottom - Dpi(pfb, 10));
   xr -= Dpi(pfb, 1) + Dpi(pfb, 8);

   SIZE size, sizeMin;
   HGDIOBJ hfontOld = SelectObject(hdc, pfb->hfontText);
   GetTextExtentPoint32W(hdc, L"99/99", 5, &sizeMin);
   GetTextExtentPoint32W(hdc, pfb->szCount, lstrlenW(pfb->szCount), &size);
   SelectObject(hdc, hfontOld);
   ReleaseDC(pfb->hwndParent, hdc);
   int cxCount = chMAX(size.cx, sizeMin.cx);
   SetRect(&pfb->rcCount, xr - cxCount, top, xr, bottom);
   xr -= cxCount + Dpi(pfb, 8);

   int yEdit = top + (cy - pfb->cyText) / 2;
   SetRect(&pfb->rcEdit, x, yEdit, chMAX(x, xr), yEdit + pfb->cyText);
   SetWindowPos(pfb->hwndEdit, NULL, pfb->rcEdit.left, pfb->rcEdit.top,
      pfb->rcEdit.right - pfb->rcEdit.left,
      pfb->rcEdit.bottom - pfb->rcEdit.top,
      SWP_NOZORDER | SWP_NOACTIVATE);
}


///////////////////////////////////////////////////////////////////////////////


void FindBar_Show(PFINDBAR pfb) {

   if (pfb->hwndEdit == NULL)
      return;
   if (!pfb->fVisible) {
      pfb->fVisible = TRUE;
      ShowWindow(pfb->hwndEdit, SW_SHOWNA);
      Invalidate(pfb);
   }
   SetFocus(pfb->hwndEdit);
   Edit_SetSel(pfb->hwndEdit, 0, -1);
}


void FindBar_Hide(PFINDBAR pfb) {

   if (!pfb->fVisible)
      return;
   pfb->fVisible = FALSE;
   pfb->iHot = pfb->iPressed = FINDBTN_NONE;
   ShowWindow(pfb->hwndEdit, SW_HIDE);
   Invalidate(pfb);
}


BOOL FindBar_IsVisible(PFINDBAR pfb) {

   return(pfb->fVisible);
}


HWND FindBar_Edit(PFINDBAR pfb) {

   return(pfb->hwndEdit);
}


void FindBar_GetQuery(PFINDBAR pfb, PWSTR psz, int cch) {

   psz[0] = 0;
   if (pfb->hwndEdit != NULL)
      GetWindowTextW(pfb->hwndEdit, psz, cch);
}


void FindBar_SetResult(PFINDBAR pfb, int iCurrent, int cMatches) {

   pfb->iCurrent = iCurrent;
   pfb->cMatches = cMatches;
   if (pfb->hwndEdit == NULL || GetWindowTextLengthW(pfb->hwndEdit) == 0)
      pfb->szCount[0] = 0;
   else
      StringCchPrintfW(pfb->szCount, chDIMOF(pfb->szCount), L"%d/%d%s",
         (cMatches > 0) ? iCurrent + 1 : 0, cMatches,
         (cMatches >= MDFIND_MAX) ? L"+" : L"");
   if (pfb->iHot != FINDBTN_NONE && !IsEnabled(pfb, pfb->iHot))
      pfb->iHot = FINDBTN_NONE;
   FindBar_Layout(pfb, pfb->cxClient, pfb->nDpi);
   Invalidate(pfb);
}


int FindBar_Bottom(PFINDBAR pfb) {

   return(pfb->fVisible ? pfb->rc.bottom : 0);
}


///////////////////////////////////////////////////////////////////////////////


void FindBar_Paint(PFINDBAR pfb, HDC hdc, const MDCONTEXT* pctx) {

   if (!pfb->fVisible)
      return;

   int nRadius = Dpi(pfb, 8);
   if (!pctx->fDark) {                  // a soft shadow lifts it off the page
      RECT rc = pfb->rc;
      OffsetRect(&rc, 0, Dpi(pfb, 2));
      InflateRect(&rc, Dpi(pfb, 2), Dpi(pfb, 2));
      Gfx_BlendRoundRect(hdc, &rc, nRadius + Dpi(pfb, 2), RGB(0, 0, 0), 10,
         NULL, NULL, 0);
      InflateRect(&rc, -Dpi(pfb, 1), -Dpi(pfb, 1));
      Gfx_BlendRoundRect(hdc, &rc, nRadius + Dpi(pfb, 1), RGB(0, 0, 0), 14,
         NULL, NULL, 0);
   }
   BOOL fFocus = (GetFocus() == pfb->hwndEdit);
   Gfx_RoundPanel(hdc, &pfb->rc, nRadius, PanelColor(pctx),
      pctx->acr[fFocus ? MDC_ACCENT : MDC_BORDER], chMAX(1, Dpi(pfb, 1)));

   int nBkMode = SetBkMode(hdc, TRANSPARENT);
   UINT uAlign = SetTextAlign(hdc, TA_TOP | TA_LEFT);
   const UINT uFmt = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;

   HGDIOBJ hfontOld = SelectObject(hdc, pfb->hfontGlyph);
   SetTextColor(hdc, pctx->acr[MDC_MUTED]);
   DrawTextW(hdc, GLYPH_SEARCH, 1, &pfb->rcIcon, uFmt);

   SelectObject(hdc, pfb->hfontText);
   DrawTextW(hdc, pfb->szCount, -1, &pfb->rcCount,
      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

   SetDCBrushColor(hdc, pctx->acr[MDC_BORDER]);
   FillRect(hdc, &pfb->rcDivider, (HBRUSH) GetStockObject(DC_BRUSH));

   static const PCWSTR s_apszGlyph[FINDBTN_COUNT] = {
      NULL, GLYPH_UP, GLYPH_DOWN, GLYPH_CLOSE
   };
   for (int b = FINDBTN_PREV; b < FINDBTN_COUNT; b++) {
      BOOL fEnabled = IsEnabled(pfb, b);
      BOOL fHot = fEnabled && pfb->iHot == b;
      if (fHot)
         Gfx_BlendRoundRect(hdc, &pfb->arcBtn[b], Dpi(pfb, 4),
            pctx->acr[(pfb->iPressed == b) ? MDC_BORDER : MDC_INLINECODEBG],
            255, NULL, NULL, 0);
      SelectObject(hdc, (b == FINDBTN_CLOSE) ? pfb->hfontGlyphSmall :
         pfb->hfontGlyph);
      SetTextColor(hdc, pctx->acr[!fEnabled ? MDC_THUMB : fHot ? MDC_TEXT :
         MDC_MUTED]);
      DrawTextW(hdc, s_apszGlyph[b], 1, &pfb->arcBtn[b], uFmt);
   }

   SelectObject(hdc, hfontOld);
   SetTextAlign(hdc, uAlign);
   SetBkMode(hdc, nBkMode);
}


HBRUSH FindBar_CtlColor(PFINDBAR pfb, HDC hdc, const MDCONTEXT* pctx) {

   COLORREF cr = PanelColor(pctx);
   if (pfb->hbrEdit == NULL || pfb->crEdit != cr) {
      if (pfb->hbrEdit != NULL)
         DeleteObject(pfb->hbrEdit);
      pfb->hbrEdit = CreateSolidBrush(cr);
      pfb->crEdit = cr;
   }
   SetTextColor(hdc, pctx->acr[MDC_TEXT]);
   SetBkColor(hdc, cr);
   return(pfb->hbrEdit);
}


///////////////////////////////////////////////////////////////////////////////
// Mouse


BOOL FindBar_HitTest(PFINDBAR pfb, int x, int y) {

   POINT pt = { x, y };
   return(pfb->fVisible && PtInRect(&pfb->rc, pt));
}


BOOL FindBar_OnMouseMove(PFINDBAR pfb, int x, int y) {

   if (!pfb->fVisible)
      return(FALSE);
   BOOL fIn = FindBar_HitTest(pfb, x, y);
   int iHot = fIn ? HitButton(pfb, x, y) : FINDBTN_NONE;
   if (iHot != FINDBTN_NONE && !IsEnabled(pfb, iHot))
      iHot = FINDBTN_NONE;
   if (pfb->iPressed != FINDBTN_NONE && iHot != pfb->iPressed)
      iHot = FINDBTN_NONE;
   if (iHot != pfb->iHot) {
      pfb->iHot = iHot;
      Invalidate(pfb);
   }
   return(fIn || pfb->iPressed != FINDBTN_NONE);
}


BOOL FindBar_OnLButtonDown(PFINDBAR pfb, int x, int y) {

   if (!FindBar_HitTest(pfb, x, y))
      return(FALSE);
   int b = HitButton(pfb, x, y);
   if (b == FINDBTN_NONE) {
      SetFocus(pfb->hwndEdit);         // the panel stands for the query box
   } else if (IsEnabled(pfb, b)) {
      pfb->iPressed = pfb->iHot = b;
      SetCapture(pfb->hwndParent);
      Invalidate(pfb);
   }
   return(TRUE);
}


BOOL FindBar_OnLButtonUp(PFINDBAR pfb, int x, int y) {

   if (pfb->iPressed == FINDBTN_NONE)
      return(FALSE);
   int b = pfb->iPressed;
   pfb->iPressed = FINDBTN_NONE;
   ReleaseCapture();
   FindBar_OnMouseMove(pfb, x, y);
   Invalidate(pfb);
   if (HitButton(pfb, x, y) == b)
      Notify(pfb, (b == FINDBTN_PREV) ? FINDCMD_PREV :
         (b == FINDBTN_NEXT) ? FINDCMD_NEXT : FINDCMD_CLOSE);
   return(TRUE);
}


void FindBar_OnCaptureLost(PFINDBAR pfb) {

   if (pfb->iPressed != FINDBTN_NONE) {
      pfb->iPressed = FINDBTN_NONE;
      Invalidate(pfb);
   }
}


//////////////////////////////// End of File //////////////////////////////////
