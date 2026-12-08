/******************************************************************************
Module:  MdLayout.c
Notices: MD Viewer
Purpose: Turns the block tree into a flat display list (MDITEM) for a given
         column width: line breaking, lists, quotes, code blocks, tables.
         Coordinates are document pixels; the list is in reading order.
******************************************************************************/


#include "MdInt.h"
#include <strsafe.h>


// Longest piece of text measured at once while breaking lines: more than a
// line can hold, so long words and lines cost linear time, not quadratic
#define CCH_SLICE    512

// An image, as the line breaker sees it (U+FFFC, OBJECT REPLACEMENT CHARACTER)
#define CH_OBJECT    0xFFFC

// Runs looked at past the end of a run for text that must stay with it, and
// the first words of runs remembered meanwhile (a power of 2, larger)
#define CRUNS_GLUE   8
#define CGLUEMEMO    16


///////////////////////////////////////////////////////////////////////////////


typedef struct {
   int     iRun;
   PCWSTR  pch;
   int     cch;
   int     ichRun;
   int     iFont;
   BYTE    bColor;
   BOOL    fCode;
   int     iLink;
   int     iImage;          // >= 0: image segment
   int     cx;
   int     cyImg;
} SEG;

typedef struct {
   int  nPx;                // font size
   int  nStyle;             // MDS_*
   BYTE bColor;
   int  nLinePct;           // line height in % of nPx
   int  nAlign;             // MDALIGN_*
} FLOWSTYLE;

// The first word of a run, measured while looking ahead for text that must
// stay with the end of the previous run: long chains of tiny runs (*a*a*a)
// are then measured once, not once per run that looks at them
typedef struct {
   int  iRun;               // -1: unused
   int  cchWord;            // without trailing blanks
   int  cx;                 // without the padding of code
} GLUEMEMO;

typedef struct {
   PMDDOC     pdoc;
   PMDCONTEXT pctx;
   PMDLAYOUT  play;
   HDC        hdc;
   int        iFontSel;
   int        em;
   int        y;
   int        nPendingMargin;
   BOOL       fContainerStart;
   BYTE       bTextColor;
   int        nListDepth;
   int        nOrdinal;        // leaf block being laid out
   int        xMin, xMax;      // room for blocks wider than the column

   BOOL       fMarker;         // pending list marker
   BOOL       fMarkerCheck;
   BOOL       fChecked;
   WCHAR      szMarker[16];
   int        xMarkerRight;

   SEG*       pSegs;
   int        cSegs, cSegsMax;
   int        xLine;
   GLUEMEMO   aGlue[CGLUEMEMO];  // by run index, modulo CGLUEMEMO
} LAYCTX, *PLAYCTX;


///////////////////////////////////////////////////////////////////////////////


static __inline int Em(PLAYCTX plc, double d) {

   return((int) (plc->em * d + 0.5));
}


static __inline int Px(PLAYCTX plc, double d) {

   return(chMAX(1, (int) (d * plc->pctx->dScale + 0.5)));
}


static int Font(PLAYCTX plc, int nFace, int nPx, int nStyle) {

   int cBefore = plc->pctx->cFonts;
   int i = MdCtx_Font(plc->pctx, nFace, nPx, nStyle);
   if (plc->pctx->cFonts != cBefore)
      plc->iFontSel = -1;      // MdCtx_Font selected the new font
   return(i);
}


static void SelFont(PLAYCTX plc, int iFont) {

   if (plc->iFontSel != iFont) {
      SelectObject(plc->hdc, plc->pctx->aFonts[iFont].hfont);
      plc->iFontSel = iFont;
   }
}


static int Measure(PLAYCTX plc, int iFont, PCWSTR pch, int cch) {

   SIZE size;
   if (cch <= 0)
      return(0);
   SelFont(plc, iFont);
   GetTextExtentPoint32W(plc->hdc, pch, cch, &size);
   return(size.cx);
}


static int Fit(PLAYCTX plc, int iFont, PCWSTR pch, int cch, int cxMax) {

   int nFit = 0;
   SIZE size;
   if (cch <= 0 || cxMax <= 0)
      return(0);
   SelFont(plc, iFont);
   GetTextExtentExPointW(plc->hdc, pch, cch, cxMax, &nFit, NULL, &size);
   if (nFit > 0 && nFit < cch && IS_HIGH_SURROGATE(pch[nFit - 1]))
      nFit--;
   return(nFit);
}


static int AddItem(PLAYCTX plc, BYTE bType, BYTE bColor, int x, int y,
   int cx, int cy) {

   PMDLAYOUT play = plc->play;
   Md_Grow(play->hheap, (PVOID*) &play->pItems, &play->cItemsMax,
      play->cItems + 1, sizeof(MDITEM));
   int i = play->cItems++;
   PMDITEM pi = &play->pItems[i];
   ZeroMemory(pi, sizeof(*pi));
   pi->bType = bType;
   pi->bColor = bColor;
   pi->x = x;
   pi->y = y;
   pi->cx = cx;
   pi->cy = cy;
   pi->iLink = -1;
   pi->iRun = -1;
   pi->nOrdinal = -1;
   return(i);
}


static void AddExtent(PLAYCTX plc, int nOrdinal, int yTop, int yBottom) {

   PMDLAYOUT play = plc->play;
   Md_Grow(play->hheap, (PVOID*) &play->pExtents, &play->cExtentsMax,
      play->cExtents + 1, sizeof(MDEXTENT));
   PMDEXTENT pe = &play->pExtents[play->cExtents++];
   pe->nOrdinal = nOrdinal;
   pe->yTop = yTop;
   pe->yBottom = chMAX(yBottom, yTop + 1);
}


///////////////////////////////////////////////////////////////////////////////
// List markers


static void EmitMarker(PLAYCTX plc, int yBase) {

   PMDCONTEXT pctx = plc->pctx;
   plc->fMarker = FALSE;

   if (plc->fMarkerCheck) {
      int s = Em(plc, 0.86);
      int yMid = yBase - Em(plc, 0.36);
      int i = AddItem(plc, MDI_CHECK, MDC_ACCENT, plc->xMarkerRight - s,
         yMid - s / 2, s, s);
      int iFont = Font(plc, MDFACE_SYMBOL, Em(plc, 0.78), MDS_BOLD);
      plc->play->pItems[i].iExtra = plc->fChecked;
      plc->play->pItems[i].wFont = (WORD) iFont;
   } else {
      int cch = lstrlenW(plc->szMarker);
      int iFont = Font(plc, MDFACE_TEXT, plc->em, 0);
      PMDFONT pf = &pctx->aFonts[iFont];
      int cx = Measure(plc, iFont, plc->szMarker, cch);
      int i = AddItem(plc, MDI_TEXT, MDC_MUTED, plc->xMarkerRight - cx,
         yBase - pf->nAscent, cx, pf->nAscent + pf->nDescent);
      PMDITEM pi = &plc->play->pItems[i];
      pi->yBase = yBase;
      pi->pch = Md_StrDup(plc->play->hheap, plc->szMarker, cch);
      pi->cch = cch;
      pi->wFont = (WORD) iFont;
   }
}


// Emits a pending marker aligned with a body text line starting at y
static void FlushMarker(PLAYCTX plc, int y) {

   if (plc->fMarker) {
      PMDFONT pf = &plc->pctx->aFonts[Font(plc, MDFACE_TEXT, plc->em, 0)];
      int cyLine = plc->em * 160 / 100;
      EmitMarker(plc, y + (cyLine - (pf->nAscent + pf->nDescent)) / 2 +
         pf->nAscent);
   }
}


///////////////////////////////////////////////////////////////////////////////
// Inline flow


static BOOL IsCJK(WCHAR c) {

   return(chINRANGE(0x2E80, c, 0x9FFF) || chINRANGE(0xAC00, c, 0xD7AF) ||
      chINRANGE(0xF900, c, 0xFAFF) || chINRANGE(0xFF00, c, 0xFFEF));
}


// Line breaking follows UAX #14 in short: closing punctuation (classes CL,
// CP, IS, EX, NS, IN) never starts a line, opening punctuation (OP) never
// ends one, and quotation marks (QU) stick to both neighbors
static BOOL IsNoBreakBefore(WCHAR c) {

   switch (c) {
   case L'!': case L'"': case L'%': case L'\'': case L')': case L',':
   case L'.': case L':': case L';': case L'?': case L']': case L'}':
   case 0x00AB: case 0x00BB:                            // guillemets
   case 0x2018: case 0x2019: case 0x201C: case 0x201D:  // curly quotes
   case 0x2025: case 0x2026: case 0x2030:               // ellipses, per mille
   case 0x2039: case 0x203A: case 0x203C:
   case 0x2047: case 0x2048: case 0x2049:
   case 0x3001: case 0x3002: case 0x3005: case 0x3009: case 0x300B:
   case 0x300D: case 0x300F: case 0x3011: case 0x3015: case 0x3017:
   case 0x3019: case 0x301B: case 0x301E: case 0x301F: case 0x303B:
   case 0x309D: case 0x309E: case 0x30A0: case 0x30FB: case 0x30FD:
   case 0x30FE:
   case 0xFF01: case 0xFF05: case 0xFF09: case 0xFF0C: case 0xFF0E:
   case 0xFF1A: case 0xFF1B: case 0xFF1F: case 0xFF3D: case 0xFF5D:
   case 0xFF60: case 0xFF61: case 0xFF63: case 0xFF64: case 0xFF65:
      return(TRUE);
   }
   return(FALSE);
}


static BOOL IsNoBreakAfter(WCHAR c) {

   switch (c) {
   case L'"': case L'\'': case L'(': case L'[': case L'{':
   case 0x00A1: case 0x00AB: case 0x00BB: case 0x00BF:
   case 0x2018: case 0x2019: case 0x201A: case 0x201C: case 0x201D:
   case 0x201E: case 0x2039: case 0x203A:
   case 0x3008: case 0x300A: case 0x300C: case 0x300E: case 0x3010:
   case 0x3014: case 0x3016: case 0x3018: case 0x301A: case 0x301D:
   case 0xFF08: case 0xFF3B: case 0xFF5B: case 0xFF5F: case 0xFF62:
      return(TRUE);
   }
   return(FALSE);
}


// TRUE if a line may break between a and b, two characters that are not
// blanks; cchWord: length of the word that ends with a. Breaks fall around
// ideographs and images, and after a hyphen or slash inside a word.
static __inline BOOL CanBreak(WCHAR a, WCHAR b, int cchWord) {

   if (a < 0x2E80 && b < 0x2E80) {                  // no ideographs, images
      if (a != L'-' && a != L'/')
         return(FALSE);
      return(cchWord > 1 && b != L'-' && b != L'/' && !IsNoBreakBefore(b));
   }
   if (IsNoBreakBefore(b) || IsNoBreakAfter(a))
      return(FALSE);
   if (IsCJK(a) || IsCJK(b) || a == CH_OBJECT || b == CH_OBJECT)
      return(TRUE);
   return((a == L'-' || a == L'/') && cchWord > 1 && b != L'-' && b != L'/');
}


// TRUE if a run that ends with a and the next one, which starts with b, must
// stay on the same line (no blank between them, no break opportunity)
static __inline BOOL Glues(WCHAR a, WCHAR b, int cchWord) {

   return(a != L' ' && b != L' ' && !CanBreak(a, b, cchWord));
}


// Returns the end of the "word" starting at i, including trailing spaces
static int NextBreak(PCWSTR pch, int i, int cch) {

   int j = i;
   while (j < cch && pch[j] != L' ') {
      j++;
      if (j < cch && pch[j] != L' ' && CanBreak(pch[j - 1], pch[j], j - i))
         break;
   }
   while (j < cch && pch[j] == L' ')
      j++;
   return(j);
}


// The text a run shows: an image that is not available shows its alternate
// text, in italics
static void RunText(PMDRUN pr, PCWSTR* ppch, int* pcch, WORD* pwFlags) {

   *ppch = pr->pch;
   *pcch = pr->cch;
   *pwFlags = pr->wFlags;
   if (pr->bType == MDR_IMAGE) {
      *pwFlags |= MDF_ITALIC;
      if (*pcch == 0) {
         *ppch = L"[image]";
         *pcch = 7;
      }
   }
}


static int RunFont(PLAYCTX plc, WORD wFlags, const FLOWSTYLE* pfs) {

   int nStyle = pfs->nStyle;
   if (wFlags & MDF_BOLD)   nStyle |= MDS_BOLD;
   if (wFlags & MDF_ITALIC) nStyle |= MDS_ITALIC;
   if (wFlags & MDF_STRIKE) nStyle |= MDS_STRIKE;
   if (wFlags & MDF_CODE)
      return(Font(plc, MDFACE_CODE, (pfs->nPx * 87 + 50) / 100, nStyle));
   return(Font(plc, MDFACE_TEXT, pfs->nPx, nStyle));
}


static void ImageSize(PLAYCTX plc, int iImage, int cxMax, int* pcx, int* pcy) {

   PMDIMAGE pimg = &plc->pdoc->pImages[iImage];
   double s = plc->pctx->dScale;
   double dcx = pimg->cx, dcy = pimg->cy;          // CSS pixels
   if (pimg->cxWant > 0 && pimg->cyWant > 0) {
      dcx = pimg->cxWant;
      dcy = pimg->cyWant;
   } else if (pimg->cxWant > 0 && dcx > 0) {      // the other side keeps
      dcy = dcy * pimg->cxWant / dcx;             // the aspect ratio
      dcx = pimg->cxWant;
   } else if (pimg->cyWant > 0 && dcy > 0) {
      dcx = dcx * pimg->cyWant / dcy;
      dcy = pimg->cyWant;
   }
   int cx = (int) (dcx * s + 0.5), cy = (int) (dcy * s + 0.5);
   if (cx > cxMax && cx > 0) {
      cy = MulDiv(cy, cxMax, cx);
      cx = cxMax;
   }
   *pcx = chMAX(cx, 1);
   *pcy = chMAX(cy, 1);
}


static SEG* NewSeg(PLAYCTX plc) {

   Md_Grow(plc->play->hheap, (PVOID*) &plc->pSegs, &plc->cSegsMax,
      plc->cSegs + 1, sizeof(SEG));
   SEG* ps = &plc->pSegs[plc->cSegs++];
   ZeroMemory(ps, sizeof(*ps));
   ps->iImage = -1;
   ps->iLink = -1;
   ps->iRun = -1;
   return(ps);
}


static BOOL JoinsLastSeg(PLAYCTX plc, int iRun, PCWSTR pch) {

   if (plc->cSegs == 0)
      return(FALSE);
   SEG* pl = &plc->pSegs[plc->cSegs - 1];
   return(pl->iImage < 0 && pl->iRun == iRun && pl->pch + pl->cch == pch);
}


static void AddTextSeg(PLAYCTX plc, int iRun, PCWSTR pch, int cch, int ichRun,
   int iFont, BYTE bColor, BOOL fCode, int iLink) {

   if (JoinsLastSeg(plc, iRun, pch)) {
      plc->pSegs[plc->cSegs - 1].cch += cch;
      return;
   }
   SEG* ps = NewSeg(plc);
   ps->iRun = iRun;
   ps->pch = pch;
   ps->cch = cch;
   ps->ichRun = ichRun;
   ps->iFont = iFont;
   ps->bColor = bColor;
   ps->fCode = fCode;
   ps->iLink = iLink;
}


static void EmitLine(PLAYCTX plc, int x, int cx, const FLOWSTYLE* pfs) {

   PMDCONTEXT pctx = plc->pctx;

   // Trailing blanks do not count
   while (plc->cSegs > 0) {
      SEG* pl = &plc->pSegs[plc->cSegs - 1];
      if (pl->iImage >= 0)
         break;
      while (!pl->fCode && pl->cch > 0 && pl->pch[pl->cch - 1] == L' ')
         pl->cch--;
      if (pl->cch > 0)
         break;
      plc->cSegs--;
   }

   int iFontBody = Font(plc, MDFACE_TEXT, pfs->nPx, pfs->nStyle);
   int nAsc = pctx->aFonts[iFontBody].nAscent;
   int nDesc = pctx->aFonts[iFontBody].nDescent;
   int yMid = pctx->aFonts[iFontBody].nCapHeight / 2;   // above the baseline
   int cxPad = Em(plc, 0.3), cyPad = Px(plc, 1.5);
   int cxTotal = 0;

   // Images stand on the baseline, or are centered on the capital letters
   // (align="middle"): their top is yBase - nAbove
   for (int s = 0; s < plc->cSegs; s++) {
      SEG* ps = &plc->pSegs[s];
      if (ps->iImage >= 0) {
         if (plc->pdoc->pImages[ps->iImage].fMiddle) {
            nAsc = chMAX(nAsc, yMid + (ps->cyImg + 1) / 2);
            nDesc = chMAX(nDesc, ps->cyImg / 2 - yMid);
         } else {
            nAsc = chMAX(nAsc, ps->cyImg);
         }
      } else {
         PMDFONT pf = &pctx->aFonts[ps->iFont];
         int cyExtra = ps->fCode ? cyPad : 0;
         ps->cx = Measure(plc, ps->iFont, ps->pch, ps->cch) +
            (ps->fCode ? 2 * cxPad : 0);
         nAsc = chMAX(nAsc, pf->nAscent + cyExtra);
         nDesc = chMAX(nDesc, pf->nDescent + cyExtra);
      }
      cxTotal += ps->cx;
   }

   int cyLine = chMAX(pfs->nPx * pfs->nLinePct / 100, nAsc + nDesc);
   int yBase = plc->y + (cyLine - (nAsc + nDesc)) / 2 + nAsc;
   int xc = x;
   if (pfs->nAlign == MDALIGN_CENTER)
      xc += chMAX(0, (cx - cxTotal) / 2);
   else if (pfs->nAlign == MDALIGN_RIGHT)
      xc += chMAX(0, cx - cxTotal);

   if (plc->fMarker)
      EmitMarker(plc, yBase);

   for (int s = 0; s < plc->cSegs; s++) {
      SEG* ps = &plc->pSegs[s];
      if (ps->iImage >= 0) {
         int nAbove = plc->pdoc->pImages[ps->iImage].fMiddle ?
            yMid + (ps->cyImg + 1) / 2 : ps->cyImg;
         int i = AddItem(plc, MDI_IMAGE, MDC_TEXT, xc, yBase - nAbove,
            ps->cx, ps->cyImg);
         plc->play->pItems[i].iExtra = ps->iImage;
         plc->play->pItems[i].iLink = ps->iLink;
      } else {
         PMDFONT pf = &pctx->aFonts[ps->iFont];
         int xText = xc, cxText = ps->cx;
         if (ps->fCode) {
            AddItem(plc, MDI_RECT, MDC_INLINECODEBG, xc,
               yBase - pf->nAscent - cyPad, ps->cx,
               pf->nAscent + pf->nDescent + 2 * cyPad);
            xText += cxPad;
            cxText -= 2 * cxPad;
         }
         // Text items span the whole line: contiguous selection, easy hits
         int i = AddItem(plc, MDI_TEXT, ps->bColor, xText, plc->y, cxText,
            cyLine);
         PMDITEM pi = &plc->play->pItems[i];
         pi->yBase = yBase;
         pi->pch = ps->pch;
         pi->cch = ps->cch;
         pi->wFont = (WORD) ps->iFont;
         pi->iLink = ps->iLink;
         pi->nOrdinal = plc->nOrdinal;
         pi->iRun = ps->iRun;
         pi->ich = ps->ichRun;
      }
      xc += ps->cx;
   }

   plc->y += cyLine;
   plc->cSegs = 0;
   plc->xLine = 0;
}


// Width of the text that follows run r with no break opportunity in between
// (the comma after a code span, the emphasis after an opening parenthesis):
// the start of the next runs, up to their first break. chLast: the last
// character of run r, cchWord: the length of its last word. A result over
// cxMax means "more than a line".
static int GlueWidth(PLAYCTX plc, PMDRUN pRuns, int cRuns, int r, WCHAR chLast,
   int cchWord, int cxMax, const FLOWSTYLE* pfs) {

   int cxGlue = 0;
   int cxPad = Em(plc, 0.3);
   int nLast = chMIN(cRuns - 1, r + CRUNS_GLUE);
   int n;
   for (n = r + 1; n <= nLast && cxGlue <= cxMax; n++) {
      PMDRUN pr = &pRuns[n];
      if (pr->bType == MDR_BREAK)
         break;
      if (pr->bType == MDR_IMAGE && Md_ImageEnsure(plc->pdoc, pr->iImage)) {
         if (!Glues(chLast, CH_OBJECT, cchWord))
            break;
         int cxImg, cyImg;
         ImageSize(plc, pr->iImage, cxMax, &cxImg, &cyImg);
         cxGlue += cxImg;
         chLast = CH_OBJECT;
         cchWord = 1;
         continue;
      }
      PCWSTR pch;
      int cch;
      WORD wFlags;
      RunText(pr, &pch, &cch, &wFlags);
      if (cch == 0)
         continue;
      if (!Glues(chLast, pch[0], cchWord))
         break;
      GLUEMEMO* pm = &plc->aGlue[n % CGLUEMEMO];
      if (pm->iRun != n) {
         int q = NextBreak(pch, 0, chMIN(cch, CCH_SLICE));
         if (q < cch && IS_LOW_SURROGATE(pch[q]))
            q++;
         int qt = q;
         while (qt > 0 && pch[qt - 1] == L' ')
            qt--;
         pm->iRun = n;
         pm->cchWord = qt;
         pm->cx = Measure(plc, RunFont(plc, wFlags, pfs), pch, qt);
      }
      cxGlue += pm->cx + ((wFlags & MDF_CODE) ? 2 * cxPad : 0);
      if (pm->cchWord < cch)       // a break opportunity inside this run
         break;
      chLast = pch[cch - 1];
      cchWord += cch;
   }
   // Still no break after CRUNS_GLUE runs (*a*a*a...): no need to know more,
   // such a chain is longer than a line
   if (n > nLast && nLast < cRuns - 1)
      return(cxMax + 1);
   return(cxGlue);
}


static void FlowRuns(PLAYCTX plc, PMDRUN pRuns, int cRuns, int x, int cx,
   const FLOWSTYLE* pfs) {

   int cxMax = chMAX(cx, 1);
   int cxPad = Em(plc, 0.3);
   plc->cSegs = 0;
   plc->xLine = 0;
   for (int i = 0; i < CGLUEMEMO; i++)
      plc->aGlue[i].iRun = -1;

   for (int r = 0; r < cRuns; r++) {
      PMDRUN pr = &pRuns[r];

      if (pr->bType == MDR_BREAK) {
         if (r + 1 < cRuns)
            EmitLine(plc, x, cx, pfs);
         continue;
      }

      if (pr->bType == MDR_IMAGE && Md_ImageEnsure(plc->pdoc, pr->iImage)) {
         int cxImg, cyImg;
         ImageSize(plc, pr->iImage, cxMax, &cxImg, &cyImg);
         int cxGlue = GlueWidth(plc, pRuns, cRuns, r, CH_OBJECT, 1, cxMax,
            pfs);
         if (cxImg + cxGlue > cxMax)     // too wide for any line: no matter
            cxGlue = 0;
         if (plc->cSegs > 0 && plc->xLine + cxImg + cxGlue > cxMax)
            EmitLine(plc, x, cx, pfs);
         SEG* ps = NewSeg(plc);
         ps->iRun = r;
         ps->iImage = pr->iImage;
         ps->iLink = pr->iLink;
         ps->cx = cxImg;
         ps->cyImg = cyImg;
         plc->xLine += cxImg;
         continue;
      }

      PCWSTR pch;
      int cch;
      WORD wFlags;
      RunText(pr, &pch, &cch, &wFlags);      // image not available: alt text
      BYTE bColor = (pr->iLink >= 0) ? MDC_LINK : pfs->bColor;
      if (pr->bType == MDR_IMAGE && pr->iLink < 0)
         bColor = MDC_MUTED;
      int iFont = RunFont(plc, wFlags, pfs);
      BOOL fCode = (wFlags & MDF_CODE) != 0;
      int cxSpace = plc->pctx->aFonts[iFont].cxSpace;

      for (int p = 0; p < cch; ) {
         // Very long words (no blanks for thousands of characters) are taken
         // a slice at a time: each line then measures only what it can hold
         int q = NextBreak(pch, p, chMIN(cch, p + CCH_SLICE));
         if (q < cch && IS_LOW_SURROGATE(pch[q]))
            q++;
         int qt = q;
         while (qt > p && pch[qt - 1] == L' ')
            qt--;
         if (qt == p && plc->cSegs == 0) {
            p = q;                           // no blanks at line start
            continue;
         }
         int ichRun = (pch == pr->pch) ? p : 0;
         BOOL fJoin = JoinsLastSeg(plc, r, pch + p);
         int cxExtra = (fCode && !fJoin) ? 2 * cxPad : 0;
         GLUEMEMO* pm = &plc->aGlue[r % CGLUEMEMO];
         int cxWord = (p == 0 && pm->iRun == r && pm->cchWord == qt) ?
            pm->cx : Measure(plc, iFont, pch + p, qt - p);

         // The last word of the run takes along what sticks to it from the
         // next runs, unless together they are too wide for any line
         int cxGlue = 0;
         if (q == cch && qt == q) {
            cxGlue = GlueWidth(plc, pRuns, cRuns, r, pch[cch - 1], q - p,
               cxMax, pfs);
            if (cxWord + (fCode ? 2 * cxPad : 0) + cxGlue > cxMax)
               cxGlue = 0;
         }

         if (plc->cSegs > 0 &&
            plc->xLine + cxWord + cxExtra + cxGlue > cxMax) {
            EmitLine(plc, x, cx, pfs);
            if (qt == p) {
               p = q;
               continue;
            }
            cxExtra = fCode ? 2 * cxPad : 0;
         }
         if (plc->cSegs == 0 && cxWord + cxExtra > cxMax) {
            // A word wider than the line: break it
            int nFit = Fit(plc, iFont, pch + p, qt - p, cxMax - cxExtra);
            if (nFit < 1)
               nFit = (IS_HIGH_SURROGATE(pch[p]) && qt - p > 1) ? 2 : 1;
            AddTextSeg(plc, r, pch + p, nFit, ichRun, iFont, bColor, fCode,
               pr->iLink);
            EmitLine(plc, x, cx, pfs);
            p += nFit;
            continue;
         }
         AddTextSeg(plc, r, pch + p, q - p, ichRun, iFont, bColor, fCode,
            pr->iLink);
         plc->xLine += cxWord + (q - qt) * cxSpace + cxExtra;
         p = q;
      }
   }
   if (plc->cSegs > 0)
      EmitLine(plc, x, cx, pfs);
}


// Minimum (longest word) and maximum (single line) widths of inline content
static void MeasureRuns(PLAYCTX plc, PMDRUN pRuns, int cRuns,
   const FLOWSTYLE* pfs, int cxLimit, int* pcxMin, int* pcxMax) {

   int cxMin = 0, cxMax = 0, cxLine = 0;
   int cxPad = Em(plc, 0.3);
   int cxGroup = 0;               // words that stick together across runs
   WCHAR chLast = L' ';           // the last character of the previous run
   int cchWord = 0;               // and the length of its last word

   for (int r = 0; r < cRuns; r++) {
      PMDRUN pr = &pRuns[r];
      if (pr->bType == MDR_BREAK) {
         cxMax = chMAX(cxMax, cxLine);
         cxLine = 0;
         chLast = L' ';
         continue;
      }
      if (pr->bType == MDR_IMAGE && Md_ImageEnsure(plc->pdoc, pr->iImage)) {
         int cxImg, cyImg;
         ImageSize(plc, pr->iImage, cxLimit, &cxImg, &cyImg);
         cxGroup = Glues(chLast, CH_OBJECT, cchWord) ? cxGroup + cxImg : cxImg;
         cxMin = chMAX(cxMin, cxGroup);
         cxLine += cxImg;
         chLast = CH_OBJECT;
         cchWord = 1;
         continue;
      }
      WORD wFlags = pr->wFlags | ((pr->bType == MDR_IMAGE) ? MDF_ITALIC : 0);
      int iFont = RunFont(plc, wFlags, pfs);
      int cxSpace = plc->pctx->aFonts[iFont].cxSpace;
      int cxExtra = (wFlags & MDF_CODE) ? 2 * cxPad : 0;
      cxLine += cxExtra;
      for (int p = 0; p < pr->cch; ) {
         int q = NextBreak(pr->pch, p, pr->cch);
         int qt = q;
         while (qt > p && pr->pch[qt - 1] == L' ')
            qt--;
         int cxWord = Measure(plc, iFont, pr->pch + p, qt - p);
         if (p == 0 && Glues(chLast, pr->pch[0], cchWord))
            cxGroup += cxWord + cxExtra;
         else
            cxGroup = cxWord + cxExtra;
         cxMin = chMAX(cxMin, cxGroup);
         cxLine += cxWord + (q - qt) * cxSpace;
         cchWord = qt - p;
         p = q;
      }
      if (pr->cch > 0)
         chLast = pr->pch[pr->cch - 1];
   }
   *pcxMin = cxMin;
   *pcxMax = chMAX(cxMax, cxLine);
}


///////////////////////////////////////////////////////////////////////////////
// Blocks


static void LayoutChildren(PLAYCTX plc, PMDBLOCK pFirst, int x, int cx);


static void BodyStyle(PLAYCTX plc, FLOWSTYLE* pfs) {

   ZeroMemory(pfs, sizeof(*pfs));
   pfs->nPx = plc->em;
   pfs->bColor = plc->bTextColor;
   pfs->nLinePct = 160;
}


static BOOL InTightList(PMDBLOCK pb) {

   PMDBLOCK pItem = pb->pParent;
   return(pItem != NULL && pItem->type == MDB_ITEM &&
      pItem->pParent != NULL && pItem->pParent->fTight);
}


static void Margins(PLAYCTX plc, PMDBLOCK pb, int* pmt, int* pmb) {

   BOOL fTight = InTightList(pb);
   *pmt = 0;
   *pmb = fTight ? 0 : Em(plc, 0.8);
   switch (pb->type) {
   case MDB_HEADING:
      *pmt = Em(plc, (pb->nLevel <= 2) ? 1.45 : 1.2);
      *pmb = Em(plc, 0.5);
      break;
   case MDB_HR:
      *pmt = *pmb = Em(plc, 1.2);
      break;
   case MDB_CODE:
   case MDB_TABLE:
      if (fTight) {
         *pmt = Em(plc, 0.3);
         *pmb = Em(plc, 0.3);
      }
      break;
   }
}


static BOOL IsSkipped(PMDBLOCK pb) {

   return(pb->fHidden || (pb->type == MDB_PARAGRAPH && pb->cRuns == 0));
}


static void LayoutHeading(PLAYCTX plc, PMDBLOCK pb, int x, int cx) {

   static const int s_anPct[] = { 100, 175, 140, 120, 105, 95, 90 };
   FLOWSTYLE fs;
   BodyStyle(plc, &fs);
   fs.nPx = plc->em * s_anPct[chCLAMP(pb->nLevel, 1, 6)] / 100;
   fs.nStyle = MDS_BOLD;
   fs.nLinePct = 130;
   fs.bColor = (pb->nLevel == 6 || plc->bTextColor == MDC_MUTED) ?
      MDC_MUTED : MDC_HEADING;
   plc->nOrdinal = pb->nOrdinal;
   if (pb->cRuns == 0) {
      FlushMarker(plc, plc->y);
      plc->y += fs.nPx * fs.nLinePct / 100;
   }
   FlowRuns(plc, pb->pRuns, pb->cRuns, x, cx, &fs);
   if (pb->nLevel <= 2) {
      plc->y += Em(plc, 0.3);
      AddItem(plc, MDI_RECT, MDC_BORDER, x, plc->y, cx, Px(plc, 1));
      plc->y += Px(plc, 1);
   }
}


// Width of the longest line of a code block
static int CodeWidth(PLAYCTX plc, int iFont, PCWSTR p, int n) {

   int cxMax = 0;
   for (int s = 0; s <= n; ) {
      int e = s;
      while (e < n && p[e] != L'\n')
         e++;
      cxMax = chMAX(cxMax, Measure(plc, iFont, p + s, e - s));
      s = e + 1;
   }
   return(cxMax);
}


// TRUE if a code block draws boxes or lines (Unicode box drawing block)
static BOOL HasBoxDrawing(PCWSTR p, int n) {

   for (int i = 0; i < n; i++) {
      if (p[i] >= 0x2500 && p[i] <= 0x257F)
         return(TRUE);
   }
   return(FALSE);
}


static void LayoutCode(PLAYCTX plc, PMDBLOCK pb, int x, int cx) {

   PMDCONTEXT pctx = plc->pctx;
   int nPx = (plc->em * 87 + 50) / 100;
   int iFont = Font(plc, MDFACE_CODE, nPx, 0);
   int padH = Em(plc, 1.0), padV = Em(plc, 0.8);
   PCWSTR p = (pb->pszText != NULL) ? pb->pszText : L"";
   int n = pb->cchText;
   if (n > 0 && p[n - 1] == L'\n')
      n--;

   // Lines longer than the column (diagrams, wide tables in text): the
   // block grows into the free space of the window, to the right and then
   // to the left; if that is not enough the font shrinks, down to 70%.
   // Lines are broken only when even that does not fit.
   int cxNeed = CodeWidth(plc, iFont, p, n);
   if (cxNeed > cx - 2 * padH) {
      plc->play->fWide = TRUE;
      int cxWant = cxNeed + 2 * padH;
      int xRight = chMAX(x + cx, chMIN(plc->xMax, x + cxWant));
      int xLeft = chMIN(x, chMAX(plc->xMin, xRight - cxWant));
      x = xLeft;
      cx = xRight - xLeft;
      int cxAvail = cx - 2 * padH;
      // Widths follow the font size: past 70% (and some hinting slack)
      // there is nothing to try, which spares huge blocks many measurings
      if (cxNeed > cxAvail && cxNeed / 10 * 7 <= cxAvail + cxAvail / 8) {
         for (int nTry = nPx - 1; nTry >= nPx * 70 / 100 && nTry >= 6; nTry--) {
            int iTry = Font(plc, MDFACE_CODE, nTry, 0);
            if (CodeWidth(plc, iTry, p, n) <= cxAvail) {
               nPx = nTry;
               iFont = iTry;
               break;
            }
         }
      }
   }

   // Box-drawing diagrams use the font's own cell height, like a terminal,
   // so that vertical lines join from one row to the next
   PMDFONT pf = &pctx->aFonts[iFont];
   int cyLine = HasBoxDrawing(p, n) ? pf->nAscent + pf->nDescent :
      chMAX(pf->nAscent + pf->nDescent, nPx * 150 / 100);
   int yOff = (cyLine - (pf->nAscent + pf->nDescent)) / 2 + pf->nAscent;
   int yTop = plc->y;
   int iBg = AddItem(plc, MDI_RECT, MDC_CODEBG, x, yTop, cx, 0);
   int y = yTop + padV;
   int xText = x + padH;
   int cxText = chMAX(cx - 2 * padH, plc->em);

   if (plc->fMarker)
      EmitMarker(plc, y + yOff);
   plc->nOrdinal = pb->nOrdinal;

   for (int s = 0; ; ) {
      int e = s;
      while (e < n && p[e] != L'\n')
         e++;
      int xc = 0;
      for (int i = s; i < e; ) {
         BYTE bColor = (pb->pbColors != NULL) ? pb->pbColors[i] : MDC_TEXT;
         int j = i + 1;
         while (j < e && ((pb->pbColors != NULL) ? pb->pbColors[j] : MDC_TEXT)
            == bColor)
            j++;
         while (i < j) {
            // A slice at a time, so that a huge line costs as much as its
            // rows, and not rows times its length
            int cchTry = chMIN(j - i, CCH_SLICE);
            if (cchTry < j - i && IS_HIGH_SURROGATE(p[i + cchTry - 1]))
               cchTry++;
            int nFit = Fit(plc, iFont, p + i, cchTry, cxText - xc);
            if (nFit == 0) {
               if (xc > 0) {
                  y += cyLine;
                  xc = 0;
                  continue;
               }
               nFit = (IS_HIGH_SURROGATE(p[i]) && i + 1 < j) ? 2 : 1;
            }
            int cxSeg = Measure(plc, iFont, p + i, nFit);
            int k = AddItem(plc, MDI_TEXT, bColor, xText + xc, y, cxSeg,
               cyLine);
            PMDITEM pi = &plc->play->pItems[k];
            pi->yBase = y + yOff;
            pi->pch = p + i;
            pi->cch = nFit;
            pi->wFont = (WORD) iFont;
            pi->nOrdinal = pb->nOrdinal;
            pi->iRun = 0;
            pi->ich = i;
            xc += cxSeg;
            i += nFit;
            if (i < j && nFit < cchTry) {
               y += cyLine;
               xc = 0;
            }
         }
      }
      y += cyLine;
      if (e >= n)
         break;
      s = e + 1;
   }
   y += padV;
   plc->play->pItems[iBg].cy = y - yTop;
   plc->y = y;
}


static void LayoutQuote(PLAYCTX plc, PMDBLOCK pb, int x, int cx) {

   int cxBar = chMAX(Px(plc, 3), Em(plc, 0.22));
   int cxGap = Em(plc, 0.9);
   int yTop = plc->y;
   int iBar = AddItem(plc, MDI_RECT, MDC_QUOTEBAR, x, yTop, cxBar, 0);
   BYTE bSave = plc->bTextColor;
   plc->bTextColor = MDC_MUTED;
   LayoutChildren(plc, pb->pFirst, x + cxBar + cxGap, cx - cxBar - cxGap);
   plc->bTextColor = bSave;
   plc->play->pItems[iBar].cy = plc->y - yTop;
}


static void LayoutList(PLAYCTX plc, PMDBLOCK pList, int x, int cx) {

   static const WCHAR s_achBullets[] = { 0x2022, 0x25E6, 0x25AA };
   int iFont = Font(plc, MDFACE_TEXT, plc->em, 0);
   int cItems = 0;
   for (PMDBLOCK pItem = pList->pFirst; pItem; pItem = pItem->pNext)
      cItems++;

   int cxIndent = Em(plc, 1.5);
   if (pList->fOrdered) {
      WCHAR sz[16];
      StringCchPrintfW(sz, chDIMOF(sz), L"%d.", pList->nStart + cItems - 1);
      cxIndent = chMAX(Em(plc, 1.6),
         Measure(plc, iFont, sz, lstrlenW(sz)) + Em(plc, 0.55));
   }

   plc->nListDepth++;
   int n = pList->nStart;
   for (PMDBLOCK pItem = pList->pFirst; pItem; pItem = pItem->pNext, n++) {
      if (pItem != pList->pFirst) {
         plc->y += pList->fTight ? Em(plc, 0.2) :
            chMAX(plc->nPendingMargin, Em(plc, 0.5));
      }
      FlushMarker(plc, plc->y);      // an outer item that starts with a list

      plc->fMarker = TRUE;
      plc->fMarkerCheck = (pItem->nTask >= 0);
      plc->fChecked = (pItem->nTask == 1);
      plc->xMarkerRight = x + cxIndent - Em(plc, 0.45);
      if (pList->fOrdered) {
         StringCchPrintfW(plc->szMarker, chDIMOF(plc->szMarker), L"%d%c", n,
            (pList->chMarker == L')') ? L')' : L'.');
      } else {
         plc->szMarker[0] = s_achBullets[(plc->nListDepth - 1) % 3];
         plc->szMarker[1] = 0;
      }

      int yItemTop = plc->y;
      plc->nPendingMargin = 0;
      LayoutChildren(plc, pItem->pFirst, x + cxIndent, cx - cxIndent);
      if (plc->fMarker) {              // empty item
         FlushMarker(plc, plc->y);
         plc->y += plc->em * 160 / 100;
         AddExtent(plc, pItem->nOrdinal, yItemTop, plc->y);
      }
   }
   plc->nListDepth--;
}


static void LayoutTable(PLAYCTX plc, PMDBLOCK pTable, int x, int cx) {

   HANDLE hheap = plc->play->hheap;
   int nCols = chMAX(pTable->cCols, 1);
   int padH = Em(plc, 0.7), padV = Em(plc, 0.35);
   int* pcxMin = (int*) Md_Alloc(hheap, nCols * sizeof(int));
   int* pcxMax = (int*) Md_Alloc(hheap, nCols * sizeof(int));
   int* pcxCol = (int*) Md_Alloc(hheap, nCols * sizeof(int));
   FLOWSTYLE fsBody, fsHead;
   BodyStyle(plc, &fsBody);
   fsBody.nLinePct = 150;
   fsHead = fsBody;
   fsHead.nStyle = MDS_BOLD;

   for (int c = 0; c < nCols; c++)
      pcxMin[c] = pcxMax[c] = 2 * padH + plc->em;
   for (PMDBLOCK pRow = pTable->pFirst; pRow; pRow = pRow->pNext) {
      int c = 0;
      for (PMDBLOCK pCell = pRow->pFirst; pCell && c < nCols;
         pCell = pCell->pNext, c++) {
         int cxMin, cxMax;
         MeasureRuns(plc, pCell->pRuns, pCell->cRuns,
            pRow->fHeader ? &fsHead : &fsBody, cx - 2 * padH, &cxMin, &cxMax);
         pcxMin[c] = chMAX(pcxMin[c], cxMin + 2 * padH);
         pcxMax[c] = chMAX(pcxMax[c], cxMax + 2 * padH + 1);
      }
   }

   int sumMin = 0, sumMax = 0;
   for (int c = 0; c < nCols; c++) {
      sumMin += pcxMin[c];
      sumMax += pcxMax[c];
   }
   for (int c = 0; c < nCols; c++) {
      if (sumMax <= cx)
         pcxCol[c] = pcxMax[c];
      else if (sumMin >= cx)
         pcxCol[c] = MulDiv(pcxMin[c], cx, sumMin);
      else
         pcxCol[c] = pcxMin[c] + MulDiv(pcxMax[c] - pcxMin[c], cx - sumMin,
            sumMax - sumMin);
   }
   int cxTable = 0;
   for (int c = 0; c < nCols; c++)
      cxTable += pcxCol[c];

   FlushMarker(plc, plc->y + padV);

   int iRow = 0;
   for (PMDBLOCK pRow = pTable->pFirst; pRow; pRow = pRow->pNext, iRow++) {
      int yRow = plc->y;
      int iBg = -1;
      if (!pRow->fHeader && (iRow % 2) == 0)
         iBg = AddItem(plc, MDI_RECT, MDC_TABLEALT, x, yRow, cxTable, 0);

      int yMax = yRow + 2 * padV + plc->em * fsBody.nLinePct / 100;
      int xc = x, c = 0;
      for (PMDBLOCK pCell = pRow->pFirst; pCell && c < nCols;
         pCell = pCell->pNext, c++) {
         FLOWSTYLE fs = pRow->fHeader ? fsHead : fsBody;
         fs.nAlign = pTable->pbAlign ? pTable->pbAlign[c] : MDALIGN_NONE;
         plc->y = yRow + padV;
         plc->nOrdinal = pCell->nOrdinal;
         FlowRuns(plc, pCell->pRuns, pCell->cRuns, xc + padH,
            pcxCol[c] - 2 * padH, &fs);
         yMax = chMAX(yMax, plc->y + padV);
         xc += pcxCol[c];
      }
      int cyRow = yMax - yRow;
      if (iBg >= 0)
         plc->play->pItems[iBg].cy = cyRow;

      xc = x;
      for (c = 0; c < nCols; c++) {
         AddItem(plc, MDI_FRAME, MDC_BORDER, xc, yRow, pcxCol[c] + 1,
            cyRow + 1);
         xc += pcxCol[c];
      }
      AddExtent(plc, pRow->nOrdinal, yRow, yRow + cyRow);
      plc->y = yRow + cyRow;
   }
   plc->y += 1;

   Md_Free(hheap, pcxMin);
   Md_Free(hheap, pcxMax);
   Md_Free(hheap, pcxCol);
}


static void LayoutBlock(PLAYCTX plc, PMDBLOCK pb, int x, int cx) {

   FLOWSTYLE fs;

   switch (pb->type) {

   case MDB_PARAGRAPH:
   case MDB_HTML:
      BodyStyle(plc, &fs);
      plc->nOrdinal = pb->nOrdinal;
      FlowRuns(plc, pb->pRuns, pb->cRuns, x, cx, &fs);
      break;

   case MDB_HEADING:
      LayoutHeading(plc, pb, x, cx);
      break;

   case MDB_CODE:
      LayoutCode(plc, pb, x, cx);
      break;

   case MDB_QUOTE:
      LayoutQuote(plc, pb, x, cx);
      break;

   case MDB_LIST:
      LayoutList(plc, pb, x, cx);
      break;

   case MDB_HR: {
      FlushMarker(plc, plc->y - Em(plc, 0.6));
      int cy = chMAX(Px(plc, 2), Em(plc, 0.12));
      AddItem(plc, MDI_RECT, MDC_BORDER, x, plc->y, cx, cy);
      plc->y += cy;
      break;
   }

   case MDB_TABLE:
      LayoutTable(plc, pb, x, cx);
      break;
   }
}


static void LayoutChildren(PLAYCTX plc, PMDBLOCK pFirst, int x, int cx) {

   plc->fContainerStart = TRUE;
   for (PMDBLOCK pb = pFirst; pb != NULL; pb = pb->pNext) {
      if (IsSkipped(pb))
         continue;
      int mt, mb;
      Margins(plc, pb, &mt, &mb);
      if (!plc->fContainerStart)
         plc->y += chMAX(plc->nPendingMargin, mt);
      plc->fContainerStart = FALSE;
      int yTop = plc->y;
      LayoutBlock(plc, pb, x, cx);
      plc->fContainerStart = FALSE;
      if (pb->pFirst == NULL && pb->type != MDB_TABLE)
         AddExtent(plc, pb->nOrdinal, yTop, plc->y);
      plc->nPendingMargin = mb;
   }
}


///////////////////////////////////////////////////////////////////////////////


void MdLayout_Free(PMDLAYOUT play) {

   if (play->hheap != NULL)
      HeapDestroy(play->hheap);
   ZeroMemory(play, sizeof(*play));
}


BOOL MdLayout_Build(PMDLAYOUT play, PMDDOC pdoc, PMDCONTEXT pctx, int cx,
   int xMin, int xMax) {

   MdLayout_Free(play);
   play->hheap = HeapCreate(HEAP_NO_SERIALIZE | HEAP_GENERATE_EXCEPTIONS,
      0, 0);
   if (play->hheap == NULL)
      return(FALSE);

   BOOL fOk = TRUE;
   __try {
      LAYCTX lc;
      ZeroMemory(&lc, sizeof(lc));
      lc.pdoc = pdoc;
      lc.pctx = pctx;
      lc.play = play;
      lc.hdc = pctx->hdc;
      lc.iFontSel = -1;
      lc.em = pctx->nEm;
      lc.bTextColor = MDC_TEXT;
      int cxCol = chMAX(cx, lc.em * 4);
      lc.xMin = chMIN(xMin, 0);
      lc.xMax = chMAX(xMax, cxCol);
      if (pdoc->pRoot != NULL)
         LayoutChildren(&lc, pdoc->pRoot->pFirst, 0, cxCol);
      play->cx = cx;
      play->cy = lc.y;
      play->xMin = xMin;
      play->xMax = xMax;

      int n = play->cItems;
      play->pnMaxBottom = (int*) Md_Alloc(play->hheap, ((SIZE_T) n + 1) *
         sizeof(int));
      play->pnMinTop = (int*) Md_Alloc(play->hheap, ((SIZE_T) n + 1) *
         sizeof(int));
      int m = INT_MIN;
      for (int i = 0; i < n; i++) {
         m = chMAX(m, play->pItems[i].y + play->pItems[i].cy);
         play->pnMaxBottom[i] = m;
      }
      m = INT_MAX;
      for (int i = n - 1; i >= 0; i--) {
         m = chMIN(m, play->pItems[i].y);
         play->pnMinTop[i] = m;
      }
   }
   __except (EXCEPTION_EXECUTE_HANDLER) {
      fOk = FALSE;
   }
   if (!fOk)
      MdLayout_Free(play);
   return(fOk);
}


///////////////////////////////////////////////////////////////////////////////


// First item whose bottom is below y (items before it are all above y)
int MdLayout_FirstVisible(PMDLAYOUT play, int y) {

   int lo = 0, hi = play->cItems;
   while (lo < hi) {
      int mid = (lo + hi) / 2;
      if (play->pnMaxBottom[mid] > y)
         hi = mid;
      else
         lo = mid + 1;
   }
   return(lo);
}


static __inline BOOL Contains(PMDITEM pi, int x, int y) {

   return(x >= pi->x && x < pi->x + pi->cx && y >= pi->y && y < pi->y + pi->cy);
}


int MdLayout_HitLink(PMDLAYOUT play, int x, int y) {

   if (play->pItems == NULL)
      return(-1);
   for (int i = MdLayout_FirstVisible(play, y);
      i < play->cItems && play->pnMinTop[i] <= y; i++) {
      PMDITEM pi = &play->pItems[i];
      if (pi->iLink >= 0 && Contains(pi, x, y))
         return(pi->iLink);
   }
   return(-1);
}


BOOL MdLayout_IsOverText(PMDLAYOUT play, int x, int y) {

   if (play->pItems == NULL)
      return(FALSE);
   for (int i = MdLayout_FirstVisible(play, y);
      i < play->cItems && play->pnMinTop[i] <= y; i++) {
      PMDITEM pi = &play->pItems[i];
      if (pi->bType == MDI_TEXT && pi->iRun >= 0 && Contains(pi, x, y))
         return(TRUE);
   }
   return(FALSE);
}


// Nearest text position to a point (vertical distance first)
BOOL MdLayout_HitPos(PMDLAYOUT play, PMDCONTEXT pctx, int x, int y,
   PMDPOS ppos) {

   int iBest = -1, dyBest = 0, dxBest = 0;
   for (int i = 0; i < play->cItems; i++) {
      PMDITEM pi = &play->pItems[i];
      if (pi->bType != MDI_TEXT || pi->iRun < 0)
         continue;
      int dy = (y < pi->y) ? pi->y - y :
         (y >= pi->y + pi->cy) ? y - (pi->y + pi->cy) + 1 : 0;
      int dx = (x < pi->x) ? pi->x - x :
         (x >= pi->x + pi->cx) ? x - (pi->x + pi->cx) + 1 : 0;
      if (iBest < 0 || dy < dyBest || (dy == dyBest && dx < dxBest)) {
         iBest = i;
         dyBest = dy;
         dxBest = dx;
      }
   }
   if (iBest < 0)
      return(FALSE);

   PMDITEM pi = &play->pItems[iBest];
   int k = 0;
   if (x >= pi->x + pi->cx) {
      k = pi->cch;
   } else if (x > pi->x) {
      int adx[256];
      int* pdx = adx;
      int cch = pi->cch;
      if (cch > chDIMOF(adx))
         pdx = (int*) HeapAlloc(GetProcessHeap(), 0, cch * sizeof(int));
      if (pdx != NULL) {
         SIZE size;
         int nFit = 0;
         SelectObject(pctx->hdc, pctx->aFonts[pi->wFont].hfont);
         GetTextExtentExPointW(pctx->hdc, pi->pch, cch, INT_MAX, &nFit, pdx,
            &size);
         int dx = x - pi->x, xPrev = 0;
         for (k = 0; k < cch; k++) {
            if (dx < (xPrev + pdx[k]) / 2)
               break;
            xPrev = pdx[k];
         }
         if (k > 0 && k < cch && IS_LOW_SURROGATE(pi->pch[k]))
            k--;
         if (pdx != adx)
            HeapFree(GetProcessHeap(), 0, pdx);
      }
   }
   ppos->nOrdinal = pi->nOrdinal;
   ppos->iRun = pi->iRun;
   ppos->ich = pi->ich + k;
   return(TRUE);
}


///////////////////////////////////////////////////////////////////////////////


void MdLayout_GetAnchor(PMDLAYOUT play, int y, int* pnOrdinal,
   int* pnPermille) {

   *pnOrdinal = -1;
   *pnPermille = 0;
   if (play->cExtents == 0)
      return;
   int lo = 0, hi = play->cExtents - 1;
   while (lo < hi) {
      int mid = (lo + hi + 1) / 2;
      if (play->pExtents[mid].yTop <= y)
         lo = mid;
      else
         hi = mid - 1;
   }
   PMDEXTENT pe = &play->pExtents[lo];
   *pnOrdinal = pe->nOrdinal;
   int cy = pe->yBottom - pe->yTop;
   *pnPermille = chCLAMP(MulDiv(y - pe->yTop, 1000, cy), 0, 1000);
   if (y < pe->yTop)
      *pnPermille = 0;
}


BOOL MdLayout_RangeRect(PMDLAYOUT play, PMDCONTEXT pctx, const MDRANGE* pr,
   RECT* prc) {

   for (int i = 0; i < play->cItems; i++) {
      PMDITEM pi = &play->pItems[i];
      int i0, i1;
      if (pi->bType != MDI_TEXT || pi->iRun < 0 ||
         !Md_ItemSpan(pi, &pr->posStart, &pr->posEnd, &i0, &i1))
         continue;
      SIZE s0 = { 0 }, s1 = { 0 };
      SelectObject(pctx->hdc, pctx->aFonts[pi->wFont].hfont);
      if (i0 > 0)
         GetTextExtentPoint32W(pctx->hdc, pi->pch, i0, &s0);
      GetTextExtentPoint32W(pctx->hdc, pi->pch, i1, &s1);
      SetRect(prc, pi->x + s0.cx, pi->y, pi->x + s1.cx, pi->y + pi->cy);
      return(TRUE);
   }
   return(FALSE);
}


int MdLayout_AnchorY(PMDLAYOUT play, int nOrdinal, int nPermille) {

   PMDEXTENT peBest = NULL;
   for (int i = 0; i < play->cExtents; i++) {
      PMDEXTENT pe = &play->pExtents[i];
      if (pe->nOrdinal >= nOrdinal) {
         peBest = pe;
         if (pe->nOrdinal == nOrdinal)
            break;
         break;
      }
   }
   if (peBest == NULL)
      return(play->cy);
   if (peBest->nOrdinal != nOrdinal)
      return(peBest->yTop);
   return(peBest->yTop + MulDiv(peBest->yBottom - peBest->yTop, nPermille,
      1000));
}


//////////////////////////////// End of File //////////////////////////////////
