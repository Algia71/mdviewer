/******************************************************************************
Module:  MdPaint.c
Notices: MD Viewer
Purpose: Paints the visible part of a display list with GDI (ClearType text,
         crisp axis-aligned shapes), including the text selection.
******************************************************************************/


#include "MdInt.h"


///////////////////////////////////////////////////////////////////////////////


int MdPos_Compare(const MDPOS* p1, const MDPOS* p2) {

   if (p1->nOrdinal != p2->nOrdinal)
      return((p1->nOrdinal < p2->nOrdinal) ? -1 : 1);
   if (p1->iRun != p2->iRun)
      return((p1->iRun < p2->iRun) ? -1 : 1);
   if (p1->ich != p2->ich)
      return((p1->ich < p2->ich) ? -1 : 1);
   return(0);
}


// Character span [*pi0, *pi1) of a text item inside the range [ps, pe)
BOOL Md_ItemSpan(const MDITEM* pi, const MDPOS* ps, const MDPOS* pe,
   int* pi0, int* pi1) {

   MDPOS a = { pi->nOrdinal, pi->iRun, pi->ich };
   MDPOS b = { pi->nOrdinal, pi->iRun, pi->ich + pi->cch };
   if (MdPos_Compare(pe, &a) <= 0 || MdPos_Compare(ps, &b) >= 0)
      return(FALSE);
   *pi0 = (MdPos_Compare(ps, &a) > 0) ? ps->ich - pi->ich : 0;
   *pi1 = (MdPos_Compare(pe, &b) < 0) ? pe->ich - pi->ich : pi->cch;
   *pi0 = chCLAMP(*pi0, 0, pi->cch);
   *pi1 = chCLAMP(*pi1, 0, pi->cch);
   return(*pi1 > *pi0);
}


// Printer drivers may ignore the DC brush (Microsoft Print to PDF does):
// on a device they get real brushes
static void Fill(HDC hdc, PMDCONTEXT pctx, const RECT* prc, COLORREF cr) {

   if (pctx->fDeviceDC) {
      HBRUSH hbr = CreateSolidBrush(cr);
      FillRect(hdc, prc, hbr);
      DeleteObject(hbr);
   } else {
      SetDCBrushColor(hdc, cr);
      FillRect(hdc, prc, (HBRUSH) GetStockObject(DC_BRUSH));
   }
}


static void Frame(HDC hdc, PMDCONTEXT pctx, const RECT* prc, COLORREF cr) {

   if (pctx->fDeviceDC) {
      HBRUSH hbr = CreateSolidBrush(cr);
      FrameRect(hdc, prc, hbr);
      DeleteObject(hbr);
   } else {
      SetDCBrushColor(hdc, cr);
      FrameRect(hdc, prc, (HBRUSH) GetStockObject(DC_BRUSH));
   }
}


static void PaintCheck(HDC hdc, PMDCONTEXT pctx, PMDITEM pi, RECT* prc) {

   if (pi->iExtra) {
      Fill(hdc, pctx, prc, pctx->acr[MDC_ACCENT]);
      UINT uAlign = SetTextAlign(hdc, TA_TOP | TA_LEFT);
      SelectObject(hdc, pctx->aFonts[pi->wFont].hfont);
      SetTextColor(hdc, pctx->acr[MDC_ACCENTTEXT]);
      DrawTextW(hdc, L"\x2713", 1, prc, DT_CENTER | DT_VCENTER | DT_SINGLELINE |
         DT_NOPREFIX | DT_NOCLIP);
      SetTextAlign(hdc, uAlign);
   } else {
      Frame(hdc, pctx, prc, pctx->acr[MDC_MUTED]);
   }
}


///////////////////////////////////////////////////////////////////////////////
// Find matches


// First match that ends after the start of a text item (matches are sorted
// and disjoint, so their ends are sorted too)
static int FirstMatch(const MDHILITE* phl, const MDPOS* pposItem) {

   int lo = 0, hi = phl->cFind;
   while (lo < hi) {
      int mid = (lo + hi) / 2;
      if (MdPos_Compare(&phl->pFind[mid].posEnd, pposItem) <= 0)
         lo = mid + 1;
      else
         hi = mid;
   }
   return(lo);
}


// Enumerates the matches inside a text item: *pk is the cursor (start it at
// -1); returns FALSE when there are no more
static BOOL NextMatchRect(HDC hdc, PMDCONTEXT pctx, const MDHILITE* phl,
   const MDITEM* pi, const RECT* prcItem, int yBase, int* pk, RECT* prc,
   BOOL* pfCurrent) {

   MDPOS posItem = { pi->nOrdinal, pi->iRun, pi->ich };
   MDPOS posEnd = { pi->nOrdinal, pi->iRun, pi->ich + pi->cch };
   int k = (*pk < 0) ? FirstMatch(phl, &posItem) : *pk + 1;
   for (; k < phl->cFind; k++) {
      const MDRANGE* pr = &phl->pFind[k];
      if (MdPos_Compare(&pr->posStart, &posEnd) >= 0)
         break;
      int i0, i1;
      if (!Md_ItemSpan(pi, &pr->posStart, &pr->posEnd, &i0, &i1))
         continue;
      SIZE s0 = { 0 }, s1 = { 0 };
      if (i0 > 0)
         GetTextExtentPoint32W(hdc, pi->pch, i0, &s0);
      GetTextExtentPoint32W(hdc, pi->pch, i1, &s1);
      PMDFONT pf = &pctx->aFonts[pi->wFont];
      int cyPad = chMAX(1, (int) (pctx->dScale * 1.5 + 0.5));
      prc->left = prcItem->left + s0.cx;
      prc->right = prcItem->left + s1.cx;
      prc->top = chMAX(prcItem->top, yBase - pf->nAscent - cyPad);
      prc->bottom = chMIN(prcItem->bottom, yBase + pf->nDescent + cyPad);
      *pfCurrent = (k == phl->iFindCurrent);
      *pk = k;
      return(TRUE);
   }
   *pk = phl->cFind;
   return(FALSE);
}


///////////////////////////////////////////////////////////////////////////////


void MdPaint(HDC hdc, PMDLAYOUT play, PMDDOC pdoc, PMDCONTEXT pctx,
   int xOrg, int yOrg, int yDocTop, int yDocBottom, int iHoverLink,
   const MDPOS* pSelStart, const MDPOS* pSelEnd, const MDHILITE* phl) {

   if (play->pItems == NULL)
      return;

   int nBkMode = SetBkMode(hdc, TRANSPARENT);
   UINT uAlign = SetTextAlign(hdc, TA_BASELINE | TA_LEFT);
   HGDIOBJ hfontOld = SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT));
   int iFontSel = -1;
   int cyLine = chMAX(1, (int) (pctx->dScale + 0.5));
   BOOL fSel = (pSelStart != NULL && pSelEnd != NULL &&
      MdPos_Compare(pSelStart, pSelEnd) < 0);
   BOOL fFind = (phl != NULL && phl->cFind > 0);

   for (int i = MdLayout_FirstVisible(play, yDocTop);
      i < play->cItems && play->pnMinTop[i] < yDocBottom; i++) {

      PMDITEM pi = &play->pItems[i];
      if (pi->y >= yDocBottom || pi->y + pi->cy <= yDocTop)
         continue;
      RECT rc = { xOrg + pi->x, yOrg + pi->y, xOrg + pi->x + pi->cx,
         yOrg + pi->y + pi->cy };

      switch (pi->bType) {

      case MDI_RECT:
         Fill(hdc, pctx, &rc, pctx->acr[pi->bColor]);
         break;

      case MDI_FRAME:
         Frame(hdc, pctx, &rc, pctx->acr[pi->bColor]);
         break;

      case MDI_IMAGE:
         Md_ImagePaint(hdc, pdoc, pi->iExtra, rc.left, rc.top, pi->cx, pi->cy);
         break;

      case MDI_CHECK:
         PaintCheck(hdc, pctx, pi, &rc);
         iFontSel = -1;
         break;

      case MDI_TEXT: {
         if (iFontSel != pi->wFont) {
            SelectObject(hdc, pctx->aFonts[pi->wFont].hfont);
            iFontSel = pi->wFont;
         }
         int i0, i1;
         if (fSel && pi->iRun >= 0 &&
            Md_ItemSpan(pi, pSelStart, pSelEnd, &i0, &i1)) {
            SIZE s0 = { 0 }, s1 = { 0 };
            if (i0 > 0)
               GetTextExtentPoint32W(hdc, pi->pch, i0, &s0);
            GetTextExtentPoint32W(hdc, pi->pch, i1, &s1);
            RECT rcSel = { rc.left + s0.cx, rc.top, rc.left + s1.cx, rc.bottom };
            Fill(hdc, pctx, &rcSel, pctx->acr[MDC_SELECTION]);
         }

         // Find matches: a colored box, the text over it in a dark color
         int yBase = yOrg + pi->yBase;
         BOOL fMatches = FALSE;
         if (fFind && pi->iRun >= 0) {
            RECT rcM;
            BOOL fCurrent;
            for (int k = -1; NextMatchRect(hdc, pctx, phl, pi, &rc, yBase, &k,
               &rcM, &fCurrent); ) {
               Fill(hdc, pctx, &rcM,
                  pctx->acr[fCurrent ? MDC_FINDCURRENT : MDC_FIND]);
               fMatches = TRUE;
            }
         }

         SetTextColor(hdc, pctx->acr[pi->bColor]);
         if (!fMatches) {
            ExtTextOutW(hdc, rc.left, yBase, 0, NULL, pi->pch, pi->cch, NULL);
         } else {
            RECT rcM;
            BOOL fCurrent;
            int nSaved = SaveDC(hdc);
            for (int k = -1; NextMatchRect(hdc, pctx, phl, pi, &rc, yBase, &k,
               &rcM, &fCurrent); )
               ExcludeClipRect(hdc, rcM.left, rcM.top, rcM.right, rcM.bottom);
            ExtTextOutW(hdc, rc.left, yBase, 0, NULL, pi->pch, pi->cch, NULL);
            RestoreDC(hdc, nSaved);       // same font, no clipping
            SetTextColor(hdc, pctx->acr[MDC_FINDTEXT]);
            for (int k = -1; NextMatchRect(hdc, pctx, phl, pi, &rc, yBase, &k,
               &rcM, &fCurrent); )
               ExtTextOutW(hdc, rc.left, yBase, ETO_CLIPPED, &rcM, pi->pch,
                  pi->cch, NULL);
         }
         if (pi->iLink >= 0 && pi->iLink == iHoverLink) {
            int yU = yOrg + pi->yBase +
               chMAX(1, pctx->aFonts[pi->wFont].nDescent / 3);
            RECT rcU = { rc.left, yU, rc.right, yU + cyLine };
            Fill(hdc, pctx, &rcU, pctx->acr[MDC_LINK]);
         }
         break;
      }
      }
   }

   SelectObject(hdc, hfontOld);
   SetTextAlign(hdc, uAlign);
   SetBkMode(hdc, nBkMode);
}


//////////////////////////////// End of File //////////////////////////////////
