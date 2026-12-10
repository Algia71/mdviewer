/******************************************************************************
Module:  TabStrip.c
Notices: MD Viewer
Purpose: The title bar of a frame: the program icon (system menu), the tabs,
         the "+" button, some free space to move the window and the window
         buttons. The active tab has the color of the page and stands on it.

         The tabs share the room there is, between TAB_MAX and TAB_MIN wide;
         when they do not fit any more the row scrolls.
******************************************************************************/


#include "FrameInt.h"
#include <commctrl.h>
#include <math.h>
#include <strsafe.h>
#include "Gfx.h"
#include "Resource.h"


///////////////////////////////////////////////////////////////////////////////


// Sizes at 96 DPI
#define NAV_LEFT         6             // Back, Forward, the icon, the tabs
#define NAV_SIZE         28
#define ICON_LEFT        72
#define ICON_SIZE        16
#define ROW_LEFT         100
#define TAB_MIN          88
#define TAB_HEIGHT       32
#define TAB_RADIUS       8
#define TAB_PAD          12
#define TABCLOSE_SIZE    18
#define TABCLOSE_MIN     88            // narrower tabs: only the active one
#define NEW_SIZE         28
#define GRAB_WIDTH       36            // free space that is always there
#define BUTTON_WIDTH     46            // minimize, maximize, close

#define GLYPH_MIN        L"\xE921"     // Segoe MDL2 Assets
#define GLYPH_MAX        L"\xE922"
#define GLYPH_RESTORE    L"\xE923"
#define GLYPH_CLOSE      L"\xE8BB"

#define CR_CLOSEHOT      RGB(0xE8, 0x11, 0x23)      // as on every window
#define CR_CLOSEDOWN     RGB(0xF1, 0x70, 0x7A)


typedef struct {
   COLORREF crStrip, crStripInactive;  // behind the tabs; not the active window
   COLORREF crHot, crPressed;          // tabs and buttons under the mouse
   COLORREF crText, crDim;             // other tabs: name, folder
   COLORREF crLine;                    // between the tabs
   COLORREF crEdge;                    // top border of the window
} STRIPCOLORS;

static const STRIPCOLORS s_scLight = {
   RGB(0xDD, 0xE2, 0xE8), RGB(0xEB, 0xEE, 0xF1),
   RGB(0xEC, 0xEF, 0xF3), RGB(0xC9, 0xD0, 0xD8),
   RGB(0x3B, 0x43, 0x4D), RGB(0x6A, 0x74, 0x80),
   RGB(0xA9, 0xB2, 0xBD), RGB(0xA6, 0xAE, 0xB8)
};

static const STRIPCOLORS s_scDark = {
   RGB(0x25, 0x2B, 0x34), RGB(0x1D, 0x22, 0x29),
   RGB(0x35, 0x3D, 0x48), RGB(0x46, 0x4F, 0x5B),
   RGB(0xB9, 0xC1, 0xCA), RGB(0x80, 0x89, 0x94),
   RGB(0x4A, 0x53, 0x5F), RGB(0x46, 0x4D, 0x57)
};


///////////////////////////////////////////////////////////////////////////////


int Frame_Dpi(PFRAME pf, int n) {

   return(MulDiv(n, pf->nDpi, 96));
}


static HFONT MakeFont(int nPx, PCWSTR pszFace, DWORD dwQuality) {

   return(CreateFontW(-nPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      dwQuality, DEFAULT_PITCH, pszFace));
}


void TabStrip_FreeFonts(PFRAME pf) {

   if (pf->hfontText != NULL)  DeleteObject(pf->hfontText);
   if (pf->hfontGlyph != NULL) DeleteObject(pf->hfontGlyph);
   if (pf->hfontSmall != NULL) DeleteObject(pf->hfontSmall);
   if (pf->hicon != NULL)      DestroyIcon(pf->hicon);
   pf->hfontText = pf->hfontGlyph = pf->hfontSmall = NULL;
   pf->hicon = NULL;
}


void TabStrip_CreateFonts(PFRAME pf) {

   TabStrip_FreeFonts(pf);
   pf->hfontText = MakeFont(Frame_Dpi(pf, 12), L"Segoe UI",
      CLEARTYPE_NATURAL_QUALITY);
   pf->hfontGlyph = MakeFont(Frame_Dpi(pf, 10), L"Segoe MDL2 Assets",
      ANTIALIASED_QUALITY);
   pf->hfontSmall = MakeFont(Frame_Dpi(pf, 8), L"Segoe MDL2 Assets",
      ANTIALIASED_QUALITY);
   int cx = Frame_Dpi(pf, ICON_SIZE);
   LoadIconWithScaleDown(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_MDVIEWER),
      cx, cx, &pf->hicon);
}


void TabStrip_Invalidate(PFRAME pf) {

   RECT rc = { 0, 0, pf->cx, pf->cyStrip };
   InvalidateRect(pf->hwnd, &rc, FALSE);
}


///////////////////////////////////////////////////////////////////////////////
// Geometry


static void StartAnimation(PFRAME pf) {

   if (!pf->fAnimating) {
      QueryPerformanceCounter(&pf->liLast);
      SetTimer(pf->hwnd, TIMER_STRIP, 8, NULL);
      pf->fAnimating = TRUE;
   }
}


void TabStrip_Layout(PFRAME pf, BOOL fAnimate) {

   // Maximized, the tabs reach the top of the screen: less space above them
   pf->yTab = Frame_Dpi(pf, IsZoomed(pf->hwnd) ? 4 : 8);
   pf->cyStrip = pf->yTab + Frame_Dpi(pf, TAB_HEIGHT);
   pf->xIcon = Frame_Dpi(pf, ICON_LEFT);
   pf->xRow = Frame_Dpi(pf, ROW_LEFT);
   int cxTabMin = Frame_Dpi(pf, TAB_MIN), cxTabMax = Frame_Dpi(pf, TAB_MAX);
   int cxNew = Frame_Dpi(pf, 6 + NEW_SIZE);
   pf->cxRow = chMAX(cxTabMin, pf->cx - 3 * Frame_Dpi(pf, BUTTON_WIDTH) -
      Frame_Dpi(pf, GRAB_WIDTH) - cxNew - pf->xRow);

   int c = chMAX(pf->cTabs, 1);
   if (pf->cxFrozen > 0 && pf->cxFrozen * c <= pf->cxRow)
      pf->cxTab = pf->cxFrozen;
   else
      pf->cxTab = chCLAMP(pf->cxRow / c, cxTabMin, cxTabMax);
   for (int i = 0; i < pf->cTabs; i++) {
      pf->pTabs[i].xTo = i * pf->cxTab;
      pf->pTabs[i].cxTo = pf->cxTab;
   }
   int cxAll = pf->cTabs * pf->cxTab;
   pf->nScrollMax = chMAX(0, cxAll - pf->cxRow);
   pf->nScrollTo = chCLAMP(pf->nScrollTo, 0, pf->nScrollMax);
   pf->xNewTo = pf->xRow + chMIN(cxAll, pf->cxRow) + Frame_Dpi(pf, 6);

   if (fAnimate && IsWindowVisible(pf->hwnd)) {
      StartAnimation(pf);
   } else {
      for (int i = 0; i < pf->cTabs; i++) {
         PTAB pt = &pf->pTabs[i];
         pt->cx = pt->cxTo;
         if (pt->pv != pf->pvDragged)
            pt->x = pt->xTo;
      }
      pf->dScroll = pf->nScrollTo;
      pf->xNew = pf->xNewTo;
   }
   TabStrip_Invalidate(pf);
}


void TabStrip_Reveal(PFRAME pf, int iTab) {

   int x = iTab * pf->cxTab, nOld = pf->nScrollTo;
   int cxMargin = Frame_Dpi(pf, 20);      // a glimpse of the next one
   if (x - cxMargin < pf->nScrollTo)
      pf->nScrollTo = x - cxMargin;
   else if (x + pf->cxTab + cxMargin > pf->nScrollTo + pf->cxRow)
      pf->nScrollTo = x + pf->cxTab + cxMargin - pf->cxRow;
   pf->nScrollTo = chCLAMP(pf->nScrollTo, 0, pf->nScrollMax);
   if (pf->nScrollTo != nOld)
      StartAnimation(pf);
}


void TabStrip_ScrollBy(PFRAME pf, int dx) {

   pf->nScrollTo = chCLAMP(pf->nScrollTo + dx, 0, pf->nScrollMax);
   StartAnimation(pf);
}


static BOOL Glide(double* pd, double dTo, double dt) {

   double d = dTo - *pd;
   if (d == 0)
      return(FALSE);
   if (fabs(d) <= 0.5)
      *pd = dTo;
   else
      *pd += d * (1.0 - exp(-dt / 0.035));
   return(TRUE);
}


void TabStrip_Animate(PFRAME pf) {

   LARGE_INTEGER li, liFreq;
   QueryPerformanceCounter(&li);
   QueryPerformanceFrequency(&liFreq);
   double dt = (double) (li.QuadPart - pf->liLast.QuadPart) /
      (double) liFreq.QuadPart;
   dt = chCLAMP(dt, 0.001, 0.05);
   pf->liLast = li;

   BOOL fBusy = Glide(&pf->dScroll, pf->nScrollTo, dt);
   fBusy |= Glide(&pf->xNew, pf->xNewTo, dt);
   for (int i = 0; i < pf->cTabs; i++) {
      PTAB pt = &pf->pTabs[i];
      fBusy |= Glide(&pt->cx, pt->cxTo, dt);
      if (pt->pv != pf->pvDragged)
         fBusy |= Glide(&pt->x, pt->xTo, dt);
   }
   if (fBusy) {
      TabStrip_Invalidate(pf);
   } else {
      KillTimer(pf->hwnd, TIMER_STRIP);
      pf->fAnimating = FALSE;
   }
}


void TabStrip_TabRect(PFRAME pf, int iTab, RECT* prc) {

   PTAB pt = &pf->pTabs[iTab];
   double x = pf->xRow + pt->x - pf->dScroll;
   prc->left = (int) floor(x + 0.5);
   prc->right = (int) floor(x + pt->cx + 0.5);
   prc->top = pf->yTab;
   prc->bottom = pf->cyStrip;
}


// The "x" of a tab; FALSE if it has none (narrow tabs)
static BOOL TabCloseRect(PFRAME pf, int iTab, const RECT* prcTab, RECT* prc) {

   int cx = Frame_Dpi(pf, TABCLOSE_SIZE);
   if (iTab != pf->iActive &&
      prcTab->right - prcTab->left < Frame_Dpi(pf, TABCLOSE_MIN))
      return(FALSE);
   prc->right = prcTab->right - Frame_Dpi(pf, 7);
   prc->left = prc->right - cx;
   prc->top = (prcTab->top + prcTab->bottom - cx) / 2;
   prc->bottom = prc->top + cx;
   return(TRUE);
}


void TabStrip_PartRect(PFRAME pf, int nPart, RECT* prc) {

   int cx = Frame_Dpi(pf, (nPart == PART_NEW) ? NEW_SIZE : NAV_SIZE);
   prc->left = (nPart == PART_NEW) ? (int) floor(pf->xNew + 0.5) :
      Frame_Dpi(pf, NAV_LEFT) + (nPart - PART_BACK) * cx;
   prc->right = prc->left + cx;
   prc->top = (pf->yTab + pf->cyStrip - cx) / 2;
   prc->bottom = prc->top + cx;
}


static void ButtonRect(PFRAME pf, int nPart, RECT* prc) {

   int cx = Frame_Dpi(pf, BUTTON_WIDTH);
   prc->left = pf->cx - (PART_CLOSE - nPart + 1) * cx;
   prc->right = prc->left + cx;
   prc->top = 0;
   prc->bottom = pf->cyStrip;
}


int TabStrip_HitTest(PFRAME pf, int x, int y, int* piTab) {

   POINT pt = { x, y };
   RECT rc, rcClose;
   *piTab = -1;
   if (x < 0 || x >= pf->cx || y < 0 || y >= pf->cyStrip)
      return(PART_NONE);
   for (int nPart = PART_MIN; nPart <= PART_CLOSE; nPart++) {
      ButtonRect(pf, nPart, &rc);
      if (PtInRect(&rc, pt))
         return(nPart);
   }
   TabStrip_PartRect(pf, PART_NEW, &rc);
   if (PtInRect(&rc, pt))
      return(PART_NEW);
   for (int nPart = PART_BACK; nPart <= PART_FORWARD; nPart++) {
      TabStrip_PartRect(pf, nPart, &rc);
      if (IsZoomed(pf->hwnd)) {        // up to the corner of the screen
         rc.top = 0;
         if (nPart == PART_BACK)
            rc.left = 0;
      }
      if (PtInRect(&rc, pt))
         return(nPart);
   }
   if (x >= pf->xIcon - Frame_Dpi(pf, 4) &&
      x < pf->xIcon + Frame_Dpi(pf, ICON_SIZE + 4))
      return(PART_ICON);

   if (x >= pf->xRow && x < pf->xRow + pf->cxRow &&
      (y >= pf->yTab || IsZoomed(pf->hwnd))) {
      for (int i = 0; i < pf->cTabs; i++) {
         TabStrip_TabRect(pf, i, &rc);
         if (x < rc.left || x >= rc.right)
            continue;
         *piTab = i;
         return((TabCloseRect(pf, i, &rc, &rcClose) && PtInRect(&rcClose, pt))
            ? PART_TABCLOSE : PART_TAB);
      }
   }
   return(PART_CAPTION);
}


///////////////////////////////////////////////////////////////////////////////
// Painting


static void DrawGlyph(HDC hdc, HFONT hfont, PCWSTR pszGlyph, const RECT* prc,
   COLORREF cr) {

   RECT rc = *prc;
   HGDIOBJ hfontOld = SelectObject(hdc, hfont);
   SetTextColor(hdc, cr);
   DrawTextW(hdc, pszGlyph, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE |
      DT_NOPREFIX);
   SelectObject(hdc, hfontOld);
}


// The glyph of the font is blurred at this size
static void DrawPlus(PFRAME pf, HDC hdc, const RECT* prc, COLORREF cr) {

   int nThick = chMAX(1, Frame_Dpi(pf, 1));
   int nArm = Frame_Dpi(pf, 5);
   int x = (prc->left + prc->right - nThick) / 2;
   int y = (prc->top + prc->bottom - nThick) / 2;
   RECT rcH = { x - nArm, y, x + nThick + nArm, y + nThick };
   RECT rcV = { x, y - nArm, x + nThick, y + nThick + nArm };
   SetDCBrushColor(hdc, cr);
   FillRect(hdc, &rcH, (HBRUSH) GetStockObject(DC_BRUSH));
   FillRect(hdc, &rcV, (HBRUSH) GetStockObject(DC_BRUSH));
}


static int TextWidth(HDC hdc, PCWSTR psz) {

   SIZE size;
   GetTextExtentPoint32W(hdc, psz, lstrlenW(psz), &size);
   return(size.cx);
}


// The name, then the folder that tells it from another tab
static void DrawLabel(PFRAME pf, HDC hdc, PTAB pt, RECT rc, COLORREF crName,
   COLORREF crFolder) {

   const UINT uFmt = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
      DT_END_ELLIPSIS;
   int cx = rc.right - rc.left;
   if (cx < Frame_Dpi(pf, 8))
      return;
   SelectObject(hdc, pf->hfontText);
   SetTextColor(hdc, crName);
   if (pt->szFolder[0] == 0) {
      DrawTextW(hdc, pt->szName, -1, &rc, uFmt);
      return;
   }
   int cxGap = Frame_Dpi(pf, 6);
   int cxName = TextWidth(hdc, pt->szName) + 1;
   int cxFolder = TextWidth(hdc, pt->szFolder) + 1 + cxGap;
   if (cxName + cxFolder > cx)
      cxName = chMIN(cxName, chMAX(cx - cxFolder, chMIN(cx / 2,
         Frame_Dpi(pf, 24))));
   RECT rcPart = rc;
   rcPart.right = rc.left + cxName;
   DrawTextW(hdc, pt->szName, -1, &rcPart, uFmt);
   rcPart.left = rcPart.right + cxGap;
   rcPart.right = rc.right;
   SetTextColor(hdc, crFolder);
   DrawTextW(hdc, pt->szFolder, -1, &rcPart, uFmt);
}


static void DrawTab(PFRAME pf, HDC hdc, int iTab, const STRIPCOLORS* psc,
   const MDCONTEXT* pctx) {

   PTAB pt = &pf->pTabs[iTab];
   BOOL fActive = (iTab == pf->iActive);
   BOOL fHot = (iTab == pf->iHot);
   RECT rc, rcText, rcClose;
   TabStrip_TabRect(pf, iTab, &rc);
   if (rc.right < pf->xRow - Frame_Dpi(pf, TAB_RADIUS) ||
      rc.left > pf->xRow + pf->cxRow + Frame_Dpi(pf, TAB_RADIUS))
      return;                          // scrolled out

   if (fActive) {
      Gfx_Tab(hdc, &rc, Frame_Dpi(pf, TAB_RADIUS), pctx->acr[MDC_BG]);
   } else if (fHot) {
      RECT rcHot = rc;
      InflateRect(&rcHot, -Frame_Dpi(pf, 2), 0);
      rcHot.top += Frame_Dpi(pf, 1);
      rcHot.bottom -= Frame_Dpi(pf, 4);
      Gfx_BlendRoundRect(hdc, &rcHot, Frame_Dpi(pf, 6), psc->crHot, 255, NULL,
         NULL, 0);
   }

   int nUp = fActive ? 0 : Frame_Dpi(pf, 1);     // optical center of the pill
   rcText = rc;
   OffsetRect(&rcText, 0, -nUp);
   rcText.left += Frame_Dpi(pf, TAB_PAD);
   rcText.right -= Frame_Dpi(pf, 8);
   if (TabCloseRect(pf, iTab, &rc, &rcClose)) {
      rcText.right = rcClose.left - Frame_Dpi(pf, 2);
      OffsetRect(&rcClose, 0, -nUp);
      BOOL fHotX = fHot && pf->nHot == PART_TABCLOSE;
      if (fHotX) {
         BOOL fDown = (pf->nPressed == PART_TABCLOSE && pf->iPressed == iTab);
         Gfx_BlendRoundRect(hdc, &rcClose, Frame_Dpi(pf, 4), fActive ?
            pctx->acr[fDown ? MDC_BORDER : MDC_INLINECODEBG] : psc->crPressed,
            255, NULL, NULL, 0);
      }
      DrawGlyph(hdc, pf->hfontSmall, GLYPH_CLOSE, &rcClose, (fActive || fHotX)
         ? pctx->acr[MDC_TEXT] : psc->crText);
   }
   DrawLabel(pf, hdc, pt, rcText, fActive ? pctx->acr[MDC_TEXT] : psc->crText,
      fActive ? pctx->acr[MDC_MUTED] : psc->crDim);
}


// Thin lines between the tabs that are neither active nor under the mouse
static void DrawLines(PFRAME pf, HDC hdc, const STRIPCOLORS* psc) {

   SetDCBrushColor(hdc, psc->crLine);
   for (int i = 0; i < pf->cTabs; i++) {
      if (i == pf->iActive || i + 1 == pf->iActive || i == pf->iHot ||
         (i + 1 == pf->iHot && i + 1 < pf->cTabs))
         continue;
      RECT rc;
      TabStrip_TabRect(pf, i, &rc);
      int cy = Frame_Dpi(pf, 8);
      rc.left = rc.right - chMAX(1, Frame_Dpi(pf, 1));
      rc.top += cy - Frame_Dpi(pf, 1);
      rc.bottom -= cy + Frame_Dpi(pf, 1);
      FillRect(hdc, &rc, (HBRUSH) GetStockObject(DC_BRUSH));
   }
}


static void DrawButtons(PFRAME pf, HDC hdc, const STRIPCOLORS* psc) {

   for (int nPart = PART_MIN; nPart <= PART_CLOSE; nPart++) {
      RECT rc;
      ButtonRect(pf, nPart, &rc);
      COLORREF crGlyph = pf->fActive ? psc->crText : psc->crDim;
      if (pf->nHot == nPart) {
         BOOL fDown = (pf->nPressed == nPart);
         BOOL fClose = (nPart == PART_CLOSE);
         SetDCBrushColor(hdc, fClose ? (fDown ? CR_CLOSEDOWN : CR_CLOSEHOT) :
            (fDown ? psc->crPressed : psc->crHot));
         FillRect(hdc, &rc, (HBRUSH) GetStockObject(DC_BRUSH));
         crGlyph = fClose ? RGB(0xFF, 0xFF, 0xFF) : psc->crText;
      }
      DrawGlyph(hdc, pf->hfontGlyph, (nPart == PART_MIN) ? GLYPH_MIN :
         (nPart == PART_CLOSE) ? GLYPH_CLOSE :
         IsZoomed(pf->hwnd) ? GLYPH_RESTORE : GLYPH_MAX, &rc, crGlyph);
   }
}


// Back and Forward, dimmed when there is nowhere to go
static void DrawNav(PFRAME pf, HDC hdc, const STRIPCOLORS* psc) {

   for (int nPart = PART_BACK; nPart <= PART_FORWARD; nPart++) {
      RECT rc;
      BOOL fBack = (nPart == PART_BACK);
      BOOL fEnabled = (pf->iActive >= 0 &&
         View_HasHistory(pf->pTabs[pf->iActive].pv, fBack));
      TabStrip_PartRect(pf, nPart, &rc);
      if (fEnabled && pf->nHot == nPart)
         Gfx_BlendRoundRect(hdc, &rc, Frame_Dpi(pf, 6),
            (pf->nPressed == nPart) ? psc->crPressed : psc->crHot, 255, NULL,
            NULL, 0);
      Gfx_Angle(hdc, &rc, Frame_Dpi(pf, 10), fBack,
         fEnabled ? psc->crText : psc->crLine);
   }
}


static BOOL IsWindows11(void) {

   static int s_n = -1;
   if (s_n < 0) {
      WCHAR sz[16] = L"";
      DWORD cb = sizeof(sz);
      RegGetValueW(HKEY_LOCAL_MACHINE,
         L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
         L"CurrentBuildNumber", RRF_RT_REG_SZ, NULL, sz, &cb);
      s_n = (_wtoi(sz) >= 22000);
   }
   return(s_n);
}


void TabStrip_Paint(PFRAME pf, HDC hdcTo) {

   if (pf->cTabs == 0 || pf->cx <= 0)
      return;
   const MDCONTEXT* pctx = View_Context(pf->pTabs[chMAX(pf->iActive, 0)].pv);
   const STRIPCOLORS* psc = pctx->fDark ? &s_scDark : &s_scLight;
   RECT rc = { 0, 0, pf->cx, pf->cyStrip };

   HDC hdc = CreateCompatibleDC(hdcTo);
   HBITMAP hbm = CreateCompatibleBitmap(hdcTo, pf->cx, pf->cyStrip);
   if (hdc != NULL && hbm != NULL) {
      HGDIOBJ hbmOld = SelectObject(hdc, hbm);
      HGDIOBJ hfontOld = SelectObject(hdc, pf->hfontText);
      SetBkMode(hdc, TRANSPARENT);
      SetDCBrushColor(hdc, pf->fActive ? psc->crStrip : psc->crStripInactive);
      FillRect(hdc, &rc, (HBRUSH) GetStockObject(DC_BRUSH));

      DrawNav(pf, hdc, psc);
      int cxIcon = Frame_Dpi(pf, ICON_SIZE);
      if (pf->hicon != NULL)
         DrawIconEx(hdc, pf->xIcon,
            (pf->yTab + pf->cyStrip - cxIcon) / 2 - Frame_Dpi(pf, 1),
            pf->hicon, cxIcon, cxIcon, 0, NULL, DI_NORMAL);

      // The row of tabs; its ends are cut only when it scrolls
      int nSaved = SaveDC(hdc);
      int nFoot = Frame_Dpi(pf, TAB_RADIUS);
      IntersectClipRect(hdc,
         pf->xRow - ((pf->dScroll > 0.5) ? 0 : nFoot), 0,
         pf->xRow + pf->cxRow +
            ((pf->dScroll < pf->nScrollMax - 0.5) ? 0 : nFoot), pf->cyStrip);
      DrawLines(pf, hdc, psc);
      for (int i = 0; i < pf->cTabs; i++) {
         if (i != pf->iActive)
            DrawTab(pf, hdc, i, psc, pctx);
      }
      if (pf->iActive >= 0)
         DrawTab(pf, hdc, pf->iActive, psc, pctx);
      RestoreDC(hdc, nSaved);

      RECT rcNew;
      TabStrip_PartRect(pf, PART_NEW, &rcNew);
      if (pf->nHot == PART_NEW)
         Gfx_BlendRoundRect(hdc, &rcNew, Frame_Dpi(pf, 6),
            (pf->nPressed == PART_NEW) ? psc->crPressed : psc->crHot, 255,
            NULL, NULL, 0);
      DrawPlus(pf, hdc, &rcNew, psc->crText);

      DrawButtons(pf, hdc, psc);
      if (!IsZoomed(pf->hwnd) && !IsWindows11()) {
         // Windows 10 draws the window border on the other three sides only
         rc.bottom = 1;
         SetDCBrushColor(hdc, psc->crEdge);
         FillRect(hdc, &rc, (HBRUSH) GetStockObject(DC_BRUSH));
      }

      BitBlt(hdcTo, 0, 0, pf->cx, pf->cyStrip, hdc, 0, 0, SRCCOPY);
      SelectObject(hdc, hfontOld);
      SelectObject(hdc, hbmOld);
   }
   if (hbm != NULL) DeleteObject(hbm);
   if (hdc != NULL) DeleteDC(hdc);
}


//////////////////////////////// End of File //////////////////////////////////
