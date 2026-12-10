/******************************************************************************
Module:  Gfx.c
Notices: MD Viewer
Purpose: Anti-aliased rounded shapes: GDI draws them 4x larger over a copy
         of the background, HALFTONE stretching scales them back down.
******************************************************************************/


#include "Gfx.h"


///////////////////////////////////////////////////////////////////////////////


#define SUPERSAMPLE   4


typedef struct {
   HDC     hdcBig, hdcSmall;
   HBITMAP hbmBig, hbmSmall;
   HGDIOBJ hbmOldBig, hbmOldSmall;
   int     cx, cy;
} SHAPE;


// Prepares a 4x copy of the destination area to draw into
static BOOL Shape_Begin(SHAPE* ps, HDC hdcDst, const RECT* prc) {

   const int k = SUPERSAMPLE;
   ZeroMemory(ps, sizeof(*ps));
   ps->cx = prc->right - prc->left;
   ps->cy = prc->bottom - prc->top;
   if (ps->cx <= 0 || ps->cy <= 0)
      return(FALSE);
   ps->hdcBig = CreateCompatibleDC(hdcDst);
   ps->hdcSmall = CreateCompatibleDC(hdcDst);
   ps->hbmBig = CreateCompatibleBitmap(hdcDst, ps->cx * k, ps->cy * k);
   ps->hbmSmall = CreateCompatibleBitmap(hdcDst, ps->cx, ps->cy);
   if (ps->hdcBig == NULL || ps->hdcSmall == NULL || ps->hbmBig == NULL ||
      ps->hbmSmall == NULL)
      return(FALSE);
   ps->hbmOldBig = SelectObject(ps->hdcBig, ps->hbmBig);
   ps->hbmOldSmall = SelectObject(ps->hdcSmall, ps->hbmSmall);
   SetStretchBltMode(ps->hdcBig, COLORONCOLOR);
   StretchBlt(ps->hdcBig, 0, 0, ps->cx * k, ps->cy * k, hdcDst, prc->left,
      prc->top, ps->cx, ps->cy, SRCCOPY);
   return(TRUE);
}


// Scales the drawing down into hdcSmall
static void Shape_Reduce(SHAPE* ps) {

   const int k = SUPERSAMPLE;
   SetStretchBltMode(ps->hdcSmall, HALFTONE);
   SetBrushOrgEx(ps->hdcSmall, 0, 0, NULL);
   StretchBlt(ps->hdcSmall, 0, 0, ps->cx, ps->cy, ps->hdcBig, 0, 0, ps->cx * k,
      ps->cy * k, SRCCOPY);
}


static void Shape_End(SHAPE* ps) {

   if (ps->hbmOldBig != NULL)   SelectObject(ps->hdcBig, ps->hbmOldBig);
   if (ps->hbmOldSmall != NULL) SelectObject(ps->hdcSmall, ps->hbmOldSmall);
   if (ps->hbmBig != NULL)      DeleteObject(ps->hbmBig);
   if (ps->hbmSmall != NULL)    DeleteObject(ps->hbmSmall);
   if (ps->hdcBig != NULL)      DeleteDC(ps->hdcBig);
   if (ps->hdcSmall != NULL)    DeleteDC(ps->hdcSmall);
}


///////////////////////////////////////////////////////////////////////////////


void Gfx_BlendRoundRect(HDC hdcDst, const RECT* prc, int nRadius,
   COLORREF crFill, BYTE bAlpha, PCWSTR pszText, HFONT hfont, COLORREF crText) {

   const int k = SUPERSAMPLE;
   SHAPE s;
   if (bAlpha != 0 && Shape_Begin(&s, hdcDst, prc)) {
      SelectObject(s.hdcBig, GetStockObject(DC_BRUSH));
      SelectObject(s.hdcBig, GetStockObject(NULL_PEN));
      SetDCBrushColor(s.hdcBig, crFill);
      RoundRect(s.hdcBig, 0, 0, s.cx * k + 1, s.cy * k + 1, nRadius * 2 * k,
         nRadius * 2 * k);
      Shape_Reduce(&s);

      if (pszText != NULL) {
         RECT rc = { 0, 0, s.cx, s.cy };
         HGDIOBJ hfontOld = SelectObject(s.hdcSmall, hfont);
         SetBkMode(s.hdcSmall, TRANSPARENT);
         SetTextColor(s.hdcSmall, crText);
         DrawTextW(s.hdcSmall, pszText, -1, &rc, DT_CENTER | DT_VCENTER |
            DT_SINGLELINE | DT_NOPREFIX);
         SelectObject(s.hdcSmall, hfontOld);
      }

      BLENDFUNCTION bf = { AC_SRC_OVER, 0, bAlpha, 0 };
      GdiAlphaBlend(hdcDst, prc->left, prc->top, s.cx, s.cy, s.hdcSmall, 0, 0,
         s.cx, s.cy, bf);
   }
   Shape_End(&s);
}


void Gfx_RoundPanel(HDC hdcDst, const RECT* prc, int nRadius,
   COLORREF crFill, COLORREF crBorder, int cxBorder) {

   const int k = SUPERSAMPLE;
   SHAPE s;
   if (Shape_Begin(&s, hdcDst, prc)) {
      SelectObject(s.hdcBig, GetStockObject(DC_BRUSH));
      SelectObject(s.hdcBig, GetStockObject(NULL_PEN));
      SetDCBrushColor(s.hdcBig, crBorder);
      RoundRect(s.hdcBig, 0, 0, s.cx * k + 1, s.cy * k + 1, nRadius * 2 * k,
         nRadius * 2 * k);
      int b = cxBorder * k, r = chMAX(0, nRadius - cxBorder);
      SetDCBrushColor(s.hdcBig, crFill);
      RoundRect(s.hdcBig, b, b, s.cx * k - b + 1, s.cy * k - b + 1, r * 2 * k,
         r * 2 * k);
      Shape_Reduce(&s);
      BitBlt(hdcDst, prc->left, prc->top, s.cx, s.cy, s.hdcSmall, 0, 0,
         SRCCOPY);
   }
   Shape_End(&s);
}


// A browser tab: round corners above, and below the sides curve outwards
// into the line it stands on
void Gfx_Tab(HDC hdcDst, const RECT* prc, int nRadius, COLORREF crFill) {

   const int k = SUPERSAMPLE;
   RECT rc = { prc->left - nRadius, prc->top, prc->right + nRadius,
      prc->bottom };
   SHAPE s;
   if (Shape_Begin(&s, hdcDst, &rc)) {
      int r = nRadius * k, c = MulDiv(r, 5523, 10000);    // Bezier circle
      int x0 = r, x1 = s.cx * k - r, y1 = s.cy * k;
      const POINT aptLeft[] = {        // from the bottom left corner
         { c, y1 }, { x0, y1 - r + c }, { x0, y1 - r },
         { x0, r }, { x0, r }, { x0, r },
         { x0, r - c }, { x0 + r - c, 0 }, { x0 + r, 0 }
      };
      const POINT aptRight[] = {
         { x1 - r, 0 }, { x1 - r, 0 }, { x1 - r, 0 },
         { x1 - r + c, 0 }, { x1, r - c }, { x1, r },
         { x1, y1 - r }, { x1, y1 - r }, { x1, y1 - r },
         { x1, y1 - r + c }, { x1 + r - c, y1 }, { x1 + r, y1 }
      };
      BeginPath(s.hdcBig);
      MoveToEx(s.hdcBig, 0, y1, NULL);
      PolyBezierTo(s.hdcBig, aptLeft, chDIMOF(aptLeft));
      PolyBezierTo(s.hdcBig, aptRight, chDIMOF(aptRight));
      CloseFigure(s.hdcBig);
      EndPath(s.hdcBig);
      SelectObject(s.hdcBig, GetStockObject(DC_BRUSH));
      SetDCBrushColor(s.hdcBig, crFill);
      FillPath(s.hdcBig);
      Shape_Reduce(&s);
      BitBlt(hdcDst, rc.left, rc.top, s.cx, s.cy, s.hdcSmall, 0, 0, SRCCOPY);
   }
   Shape_End(&s);
}


void Gfx_Angle(HDC hdcDst, const RECT* prc, int cy, BOOL fLeft, COLORREF cr) {

   const int k = SUPERSAMPLE;
   SHAPE s;
   if (Shape_Begin(&s, hdcDst, prc)) {
      LOGBRUSH lb = { BS_SOLID, cr, 0 };
      HPEN hpen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND |
         PS_JOIN_ROUND, (DWORD) (cy * k * 3 / 20), &lb, 0, NULL);
      if (hpen != NULL) {
         int x = s.cx * k / 2, y = s.cy * k / 2, d = cy * k / 2;
         int dx = fLeft ? d / 2 : -d / 2;
         const POINT apt[] = {
            { x + dx, y - d }, { x - dx, y }, { x + dx, y + d }
         };
         HGDIOBJ hpenOld = SelectObject(s.hdcBig, hpen);
         Polyline(s.hdcBig, apt, chDIMOF(apt));
         SelectObject(s.hdcBig, hpenOld);
         DeleteObject(hpen);
         Shape_Reduce(&s);
         BitBlt(hdcDst, prc->left, prc->top, s.cx, s.cy, s.hdcSmall, 0, 0,
            SRCCOPY);
      }
   }
   Shape_End(&s);
}


//////////////////////////////// End of File //////////////////////////////////
