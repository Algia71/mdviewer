/******************************************************************************
Module:  Print.c
Notices: MD Viewer
Purpose: Printing: the standard print dialog; the document laid out again
         for the paper (light theme, 10.5 pt text, measured on the printer);
         page breaks that never cut a line of text and keep headings with
         what follows; a footer with the file name and the page number.
******************************************************************************/


#include "Print.h"
#include <strsafe.h>


///////////////////////////////////////////////////////////////////////////////


#define PRINT_PT        10.5          // body text on paper (screen: 11.25 pt)
#define FOOTER_PT       8.0
#define MARGIN_SIDE     20.0          // millimeters from the paper edges
#define MARGIN_TOP      18.0
#define MARGIN_BOTTOM   22.0
#define FOOTER_BASE     12.0          // footer baseline, from the bottom edge
#define OVERHANG        10.0          // side margin that wide code may use

typedef struct {
   int yTop, yBottom;                 // document coordinates
} PAGE, *PPAGE;

static HGLOBAL s_hDevMode, s_hDevNames;     // the printer chosen last time


///////////////////////////////////////////////////////////////////////////////


static __inline int Mm(double dMm, int nDpi) {

   return((int) (dMm * nDpi / 25.4 + 0.5));
}


// Items a page break must not cut through
static __inline BOOL IsSolid(const MDITEM* pi) {

   return(pi->bType == MDI_TEXT || pi->bType == MDI_IMAGE ||
      pi->bType == MDI_CHECK);
}


// The break of a page starting at yTop: at most yLimit, moved up above any
// line of text or image it would cut (unless that starts the page: it is
// taller than a page), above a table row or code block whose top would be
// left as a sliver (within cyTol), and above a heading that would end the
// page
static int PageBreak(PMDLAYOUT play, PMDDOC pdoc, int yTop, int yLimit,
   int cyTol) {

   int yBreak = yLimit;
   for (BOOL fMoved = TRUE; fMoved; ) {
      fMoved = FALSE;
      for (int i = 0; i < play->cItems; i++) {
         const MDITEM* pi = &play->pItems[i];
         if (pi->y > yTop && pi->y < yBreak && pi->y + pi->cy > yBreak &&
            (IsSolid(pi) || pi->y >= yBreak - cyTol)) {
            yBreak = pi->y;
            fMoved = TRUE;
         }
      }
   }

   const MDEXTENT* peLast = NULL;
   for (int i = 0; i < play->cExtents; i++) {
      const MDEXTENT* pe = &play->pExtents[i];
      if (pe->yTop < yBreak && (peLast == NULL || pe->yTop > peLast->yTop))
         peLast = pe;
   }
   if (peLast != NULL && peLast->yTop > yTop &&
      peLast->nOrdinal >= 0 && peLast->nOrdinal < pdoc->cBlocks &&
      pdoc->ppBlocks[peLast->nOrdinal]->type == MDB_HEADING)
      yBreak = peLast->yTop;
   return(yBreak);
}


// Where the page after a break starts: blank space is skipped, a block cut
// by the break (code background, table) continues at once
static int NextTop(PMDLAYOUT play, int yBreak) {

   int y = INT_MAX;
   for (int i = 0; i < play->cItems; i++) {
      const MDITEM* pi = &play->pItems[i];
      if (pi->cy > 0 && pi->y + pi->cy > yBreak)
         y = chMIN(y, chMAX(pi->y, yBreak));
   }
   return(y);
}


// Returns the number of pages (*ppPages: process heap)
static int Paginate(PMDLAYOUT play, PMDDOC pdoc, int cyPage, int cyTol,
   PPAGE* ppPages) {

   int cPages = 0, cPagesMax = 16;
   PPAGE pPages = (PPAGE) HeapAlloc(GetProcessHeap(), 0,
      cPagesMax * sizeof(PAGE));
   if (pPages == NULL)
      return(0);

   int y = 0;
   do {
      int yBreak = y + cyPage;
      if (yBreak >= play->cy)
         yBreak = play->cy;
      else
         yBreak = PageBreak(play, pdoc, y, yBreak, cyTol);
      if (yBreak <= y)
         yBreak = y + cyPage;
      if (cPages == cPagesMax) {
         PPAGE pNew = (PPAGE) HeapReAlloc(GetProcessHeap(), 0, pPages,
            2 * cPagesMax * sizeof(PAGE));
         if (pNew == NULL)
            break;
         pPages = pNew;
         cPagesMax *= 2;
      }
      pPages[cPages].yTop = y;
      pPages[cPages].yBottom = yBreak;
      cPages++;
      y = NextTop(play, yBreak);
   } while (y < play->cy);

   *ppPages = pPages;
   return(cPages);
}


static BOOL InRanges(int nPage, const PRINTPAGERANGE* pRanges, int cRanges) {

   if (pRanges == NULL)
      return(TRUE);
   for (int i = 0; i < cRanges; i++) {
      if ((DWORD) nPage >= pRanges[i].nFromPage &&
         (DWORD) nPage <= pRanges[i].nToPage)
         return(TRUE);
   }
   return(FALSE);
}


static void PaintFooter(HDC hdc, PMDCONTEXT pctx, int iFont, PCWSTR pszName,
   int nPage, int cPages, int xLeft, int xRight, int yBase) {

   PMDFONT pf = &pctx->aFonts[iFont];
   WCHAR szPage[32];
   StringCchPrintfW(szPage, chDIMOF(szPage), L"%d / %d", nPage, cPages);

   HGDIOBJ hfontOld = SelectObject(hdc, pf->hfont);
   int nBkMode = SetBkMode(hdc, TRANSPARENT);
   UINT uAlign = SetTextAlign(hdc, TA_TOP | TA_LEFT);
   SetTextColor(hdc, pctx->acr[MDC_MUTED]);
   RECT rc = { xLeft, yBase - pf->nAscent, xRight, yBase + pf->nDescent };
   DrawTextW(hdc, szPage, -1, &rc, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX |
      DT_NOCLIP);
   SIZE size;
   GetTextExtentPoint32W(hdc, szPage, lstrlenW(szPage), &size);
   rc.right -= size.cx + 3 * pf->cxSpace;
   DrawTextW(hdc, pszName, -1, &rc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX |
      DT_END_ELLIPSIS);
   SetTextAlign(hdc, uAlign);
   SetBkMode(hdc, nBkMode);
   SelectObject(hdc, hfontOld);
}


///////////////////////////////////////////////////////////////////////////////


PCWSTR Print_MenuText(void) {

   return((PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN)
      ? L"Stampa...\tCtrl+P" : L"Print...\tCtrl+P");
}


BOOL Print_ToDC(HDC hdc, PMDDOC pdoc, PCWSTR pszName, PCWSTR pszOutput,
   const PRINTPAGERANGE* pRanges, int cRanges, int cCopies) {

   // The content box, in device coordinates (origin: the printable area)
   int nDpiX = GetDeviceCaps(hdc, LOGPIXELSX);
   int nDpiY = GetDeviceCaps(hdc, LOGPIXELSY);
   int cxRes = GetDeviceCaps(hdc, HORZRES), cyRes = GetDeviceCaps(hdc, VERTRES);
   int cxPaper = GetDeviceCaps(hdc, PHYSICALWIDTH);
   int cyPaper = GetDeviceCaps(hdc, PHYSICALHEIGHT);
   int xOff = GetDeviceCaps(hdc, PHYSICALOFFSETX);
   int yOff = GetDeviceCaps(hdc, PHYSICALOFFSETY);
   if (cxPaper <= 0 || cyPaper <= 0) {
      cxPaper = cxRes;
      cyPaper = cyRes;
      xOff = yOff = 0;
   }
   int xLeft = chMAX(Mm(MARGIN_SIDE, nDpiX), xOff) - xOff;
   int xRight = chMIN(cxPaper - Mm(MARGIN_SIDE, nDpiX), xOff + cxRes) - xOff;
   int yTop = chMAX(Mm(MARGIN_TOP, nDpiY), yOff) - yOff;
   int yBottom = chMIN(cyPaper - Mm(MARGIN_BOTTOM, nDpiY), yOff + cyRes) - yOff;
   int yFooter = chMIN(cyPaper - Mm(FOOTER_BASE, nDpiY),
      yOff + cyRes - Mm(2.0, nDpiY)) - yOff;
   if (nDpiX <= 0 || nDpiY <= 0 || xRight - xLeft < nDpiX ||
      yBottom - yTop < nDpiY) {
      SetLastError(ERROR_INVALID_PARAMETER);
      return(FALSE);
   }

   MDCONTEXT ctx;
   MDLAYOUT lay = { 0 };
   PPAGE pPages = NULL;
   int cPages = 0;
   MdCtx_InitDevice(&ctx, hdc);
   MdCtx_SetScale(&ctx, nDpiY / 96.0 * PRINT_PT / (MD_BASE_EM * 0.75));
   MdCtx_SetTheme(&ctx, FALSE);
   int cxCol = xRight - xLeft, cxOver = Mm(OVERHANG, nDpiX);
   BOOL fOk = MdLayout_Build(&lay, pdoc, &ctx, cxCol, -chMIN(cxOver, xLeft),
      cxCol + chMIN(cxOver, cxRes - xRight));
   if (fOk)
      cPages = Paginate(&lay, pdoc, yBottom - yTop, ctx.nEm, &pPages);
   fOk = (cPages > 0);
   int iFooter = MdCtx_Font(&ctx, MDFACE_TEXT,
      (int) (FOOTER_PT * nDpiY / 72.0 + 0.5), 0);
   DWORD dwErr = fOk ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;

   BOOL fStarted = FALSE;
   if (fOk) {
      DOCINFOW di = { sizeof(di) };
      di.lpszDocName = pszName;
      di.lpszOutput = pszOutput;
      fStarted = fOk = (StartDocW(hdc, &di) > 0);
      if (!fOk)
         dwErr = GetLastError();
   }
   for (int nCopy = 0; fOk && nCopy < chMAX(cCopies, 1); nCopy++) {
      for (int i = 0; fOk && i < cPages; i++) {
         if (!InRanges(i + 1, pRanges, cRanges))
            continue;
         if (StartPage(hdc) <= 0) {
            dwErr = GetLastError();
            fOk = FALSE;
            break;
         }
         PPAGE pp = &pPages[i];
         int nSaved = SaveDC(hdc);
         IntersectClipRect(hdc, 0, yTop, cxRes, yTop + pp->yBottom - pp->yTop);
         MdPaint(hdc, &lay, pdoc, &ctx, xLeft, yTop - pp->yTop, pp->yTop,
            pp->yBottom, -1, NULL, NULL, NULL);
         RestoreDC(hdc, nSaved);
         PaintFooter(hdc, &ctx, iFooter, pszName, i + 1, cPages, xLeft, xRight,
            yFooter);
         if (EndPage(hdc) <= 0) {
            dwErr = GetLastError();
            fOk = FALSE;
         }
      }
   }
   if (fStarted) {
      if (fOk)
         EndDoc(hdc);
      else
         AbortDoc(hdc);
   }

   if (pPages != NULL)
      HeapFree(GetProcessHeap(), 0, pPages);
   MdLayout_Free(&lay);
   MdCtx_Destroy(&ctx);
   SetLastError(dwErr);
   return(fOk);
}


// The dialog frees or changes the settings it receives, and more windows may
// print at the same time: each works on a copy
static HGLOBAL CopyGlobal(HGLOBAL h) {

   SIZE_T cb = (h != NULL) ? GlobalSize(h) : 0;
   HGLOBAL hNew = (cb > 0) ? GlobalAlloc(GMEM_MOVEABLE, cb) : NULL;
   if (hNew != NULL) {
      CopyMemory(GlobalLock(hNew), GlobalLock(h), cb);
      GlobalUnlock(h);
      GlobalUnlock(hNew);
   }
   return(hNew);
}


static void FreeGlobal(HGLOBAL h) {

   if (h != NULL)
      GlobalFree(h);
}


void Print_Show(HWND hwndOwner, PMDDOC pdoc, PCWSTR pszName) {

   PRINTPAGERANGE aRanges[16];
   PRINTDLGEXW pd = { sizeof(pd) };
   pd.hwndOwner = hwndOwner;
   pd.hDevMode = CopyGlobal(s_hDevMode);
   pd.hDevNames = CopyGlobal(s_hDevNames);
   pd.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOCURRENTPAGE |
      PD_USEDEVMODECOPIESANDCOLLATE;
   pd.nMaxPageRanges = chDIMOF(aRanges);
   pd.lpPageRanges = aRanges;
   pd.nMinPage = 1;
   pd.nMaxPage = 9999;                 // the pages are known once printing
   pd.nCopies = 1;
   pd.nStartPage = START_PAGE_GENERAL;
   if (FAILED(PrintDlgExW(&pd))) {
      FreeGlobal(pd.hDevMode);
      FreeGlobal(pd.hDevNames);
      return;
   }

   FreeGlobal(s_hDevMode);             // the same printer and settings
   FreeGlobal(s_hDevNames);            //   next time
   s_hDevMode = pd.hDevMode;
   s_hDevNames = pd.hDevNames;
   if (pd.dwResultAction == PD_RESULT_PRINT && pd.hDC != NULL) {
      HCURSOR hcurOld = SetCursor(LoadCursor(NULL, IDC_WAIT));
      BOOL fRanges = ((pd.Flags & PD_PAGENUMS) != 0);
      BOOL fOk = Print_ToDC(pd.hDC, pdoc, pszName, NULL,
         fRanges ? aRanges : NULL, fRanges ? (int) pd.nPageRanges : 0,
         (int) pd.nCopies);
      DWORD dwErr = GetLastError();
      SetCursor(hcurOld);
      if (!fOk && dwErr != ERROR_CANCELLED) {
         WCHAR szErr[256] = L"", szMsg[400];
         FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            NULL, dwErr, 0, szErr, chDIMOF(szErr), NULL);
         StringCchPrintfW(szMsg, chDIMOF(szMsg),
            L"The document could not be printed.\n\n%s", szErr);
         MessageBoxW(hwndOwner, szMsg, L"MD Viewer", MB_OK | MB_ICONWARNING);
      }
   }
   if (pd.hDC != NULL)
      DeleteDC(pd.hDC);
}


//////////////////////////////// End of File //////////////////////////////////
