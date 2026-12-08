/******************************************************************************
Module:  MdExport.c
Notices: MD Viewer
Purpose: Selection ranges and clipboard export. A selection is a pair of
         MDPOS; export walks the block tree and writes, for the selected
         part, both CF_HTML (formatting and tables) and CF_UNICODETEXT
         (tables tab-separated), or the Markdown source lines.
******************************************************************************/


#include "MdInt.h"
#include <shlwapi.h>
#include <strsafe.h>


///////////////////////////////////////////////////////////////////////////////


#define POS_END   0x7FFFFFFF


void MdDoc_AllRange(PMDDOC pdoc, PMDPOS pStart, PMDPOS pEnd) {

   UNREFERENCED_PARAMETER(pdoc);
   pStart->nOrdinal = pStart->iRun = pStart->ich = 0;
   pEnd->nOrdinal = POS_END;
   pEnd->iRun = pEnd->ich = 0;
}


void MdDoc_BlockRange(PMDDOC pdoc, const MDPOS* ppos, PMDPOS pStart,
   PMDPOS pEnd) {

   UNREFERENCED_PARAMETER(pdoc);
   pStart->nOrdinal = pEnd->nOrdinal = ppos->nOrdinal;
   pStart->iRun = pStart->ich = 0;
   pEnd->iRun = POS_END;
   pEnd->ich = 0;
}


BOOL MdDoc_TableRange(PMDDOC pdoc, const MDPOS* ppos, PMDPOS pStart,
   PMDPOS pEnd) {

   if (pdoc == NULL || ppos->nOrdinal < 0 || ppos->nOrdinal >= pdoc->cBlocks)
      return(FALSE);
   PMDBLOCK pb = pdoc->ppBlocks[ppos->nOrdinal];
   while (pb != NULL && pb->type != MDB_TABLE)
      pb = pb->pParent;
   if (pb == NULL)
      return(FALSE);
   pStart->nOrdinal = pb->nOrdinal;          // before its first cell
   pStart->iRun = pStart->ich = 0;
   pEnd->nOrdinal = pb->nLastOrdinal;        // the end of its last cell
   pEnd->iRun = POS_END;
   pEnd->ich = 0;
   return(TRUE);
}


static BOOL IsWordChar(WCHAR c) {

   return(IsCharAlphaNumericW(c) || c == L'_');
}


void MdDoc_WordRange(PMDDOC pdoc, const MDPOS* ppos, PMDPOS pStart,
   PMDPOS pEnd) {

   *pStart = *pEnd = *ppos;
   if (pdoc == NULL || ppos->nOrdinal < 0 || ppos->nOrdinal >= pdoc->cBlocks)
      return;
   PMDBLOCK pb = pdoc->ppBlocks[ppos->nOrdinal];
   PCWSTR pch;
   int cch;
   if (pb->type == MDB_CODE) {
      pch = pb->pszText;
      cch = pb->cchText;
   } else if (ppos->iRun >= 0 && ppos->iRun < pb->cRuns &&
      pb->pRuns[ppos->iRun].bType == MDR_TEXT) {
      pch = pb->pRuns[ppos->iRun].pch;
      cch = pb->pRuns[ppos->iRun].cch;
   } else {
      return;
   }
   if (pch == NULL)
      return;

   int i = chCLAMP(ppos->ich, 0, cch), s = i, e = i;
   if ((i < cch && IsWordChar(pch[i])) || (i > 0 && IsWordChar(pch[i - 1]))) {
      while (s > 0 && IsWordChar(pch[s - 1]))
         s--;
      while (e < cch && IsWordChar(pch[e]))
         e++;
   } else if (i < cch) {
      e = i + 1;
   }
   pStart->ich = s;
   pEnd->ich = e;
}


///////////////////////////////////////////////////////////////////////////////


typedef struct {
   PMDDOC pdoc;
   MDPOS  start, end;
   MDSTR  text;
   MDSTR  html;
   WCHAR  szPrefix[48];       // pending list marker for the plain text
   int    nDepth;
   BOOL   fBlankNext;         // a top-level list starts: blank line first
   SIZE_T cbImages;           // image bytes that may still go into the HTML
} EXPORT, *PEXPORT;


// Pictures embedded in one copy, in all: beyond it images are file links
#define CB_IMAGES_MAX   (32 * 1024 * 1024)


static void Str(MDSTR* ps, PCWSTR psz) {

   MdStr_Append(ps, psz, lstrlenW(psz));
}


static void HtmlEsc(MDSTR* ps, PCWSTR pch, int cch) {

   for (int i = 0; i < cch; i++) {
      switch (pch[i]) {
      case L'&':   Str(ps, L"&amp;");  break;
      case L'<':   Str(ps, L"&lt;");   break;
      case L'>':   Str(ps, L"&gt;");   break;
      case L'"':   Str(ps, L"&quot;"); break;
      case 0x00A0: Str(ps, L"&nbsp;"); break;
      default:     MdStr_AppendCh(ps, pch[i]); break;
      }
   }
}


static BOOL InTightList(PMDBLOCK pb) {

   PMDBLOCK pItem = pb->pParent;
   return(pItem != NULL && pItem->type == MDB_ITEM &&
      pItem->pParent != NULL && pItem->pParent->fTight);
}


// The selected part of a leaf block, if any
static BOOL LeafRange(PEXPORT pe, PMDBLOCK pb, PMDPOS ps, PMDPOS pe2) {

   MDPOS bs = { pb->nOrdinal, 0, 0 }, be = { pb->nOrdinal, POS_END, 0 };
   *ps = (MdPos_Compare(&pe->start, &bs) > 0) ? pe->start : bs;
   *pe2 = (MdPos_Compare(&pe->end, &be) < 0) ? pe->end : be;
   return(MdPos_Compare(ps, pe2) < 0);
}


static BOOL HasContent(PEXPORT pe, PMDBLOCK pb) {

   if (pb->fHidden || pb->nLastOrdinal < pe->start.nOrdinal ||
      pb->nOrdinal > pe->end.nOrdinal)
      return(FALSE);
   if (pb->pFirst == NULL) {
      MDPOS s, e;
      if (pb->type == MDB_PARAGRAPH && pb->cRuns == 0)
         return(FALSE);
      return(pb->type != MDB_LIST && pb->type != MDB_ITEM &&
         pb->type != MDB_QUOTE && pb->type != MDB_TABLE &&
         LeafRange(pe, pb, &s, &e));
   }
   for (PMDBLOCK pChild = pb->pFirst; pChild; pChild = pChild->pNext) {
      if (HasContent(pe, pChild))
         return(TRUE);
   }
   return(FALSE);
}


// Plain text separator between leaf blocks, then any pending list marker
static void TextBreak(PEXPORT pe, BOOL fBlankLine) {

   if (pe->text.cch > 0) {
      Str(&pe->text, L"\r\n");
      if (fBlankLine || pe->fBlankNext)
         Str(&pe->text, L"\r\n");
   }
   pe->fBlankNext = FALSE;
   if (pe->szPrefix[0] != 0) {
      Str(&pe->text, pe->szPrefix);
      pe->szPrefix[0] = 0;
   }
}


// The picture itself goes into the HTML (a data: URL): a link to a local file
// means nothing to web apps like Google Docs, or on another computer. Images
// that are not loaded (web addresses, missing files) keep their address.
static void ImageHtml(PEXPORT pe, PMDRUN pr) {

   PMDIMAGE pimg = &pe->pdoc->pImages[pr->iImage];
   int cchStart = pe->html.cch;
   Str(&pe->html, L"<img src=\"");
   if (!Md_ImageAppendDataUrl(pe->pdoc, pr->iImage, &pe->html,
      &pe->cbImages)) {
      if (pimg->fBuiltIn) {            // the application's own: no address
         pe->html.cch = cchStart;
         pe->html.p[cchStart] = 0;
         return;
      }
      WCHAR szPath[MAX_PATH * 2], szUrl[MAX_PATH * 3];
      PCWSTR pszSrc = pimg->pszSrc;
      if (Md_ImageResolvePath(pe->pdoc, pimg->pszSrc, szPath,
         chDIMOF(szPath))) {
         DWORD cch = chDIMOF(szUrl);
         if (SUCCEEDED(UrlCreateFromPathW(szPath, szUrl, &cch, 0)))
            pszSrc = szUrl;
      }
      HtmlEsc(&pe->html, pszSrc, lstrlenW(pszSrc));
   }
   Str(&pe->html, L"\"");

   // The size the document asks for (<img width height>), as on the screen
   int cx = pimg->cxWant, cy = pimg->cyWant;
   if (cx > 0 && cy <= 0 && pimg->cx > 0)
      cy = MulDiv(pimg->cy, cx, pimg->cx);
   else if (cy > 0 && cx <= 0 && pimg->cy > 0)
      cx = MulDiv(pimg->cx, cy, pimg->cy);
   if (cx > 0 && cy > 0) {
      WCHAR sz[64];
      StringCchPrintfW(sz, chDIMOF(sz), L" width=\"%d\" height=\"%d\"", cx, cy);
      Str(&pe->html, sz);
   }
   if (pimg->fMiddle)
      Str(&pe->html, L" style=\"vertical-align:middle\"");
   Str(&pe->html, L" alt=\"");
   HtmlEsc(&pe->html, pr->pch, pr->cch);
   Str(&pe->html, L"\">");
}


static void ExportRuns(PEXPORT pe, PMDBLOCK pb, const MDPOS* ps,
   const MDPOS* pe2) {

   int nOrd = pb->nOrdinal;
   int rFirst = (ps->nOrdinal == nOrd) ? ps->iRun : 0;
   int rLast = (pe2->nOrdinal == nOrd) ? chMIN(pe2->iRun, pb->cRuns - 1) :
      pb->cRuns - 1;
   int cchText0 = pe->text.cch;

   for (int r = chMAX(rFirst, 0); r <= rLast; r++) {
      PMDRUN pr = &pb->pRuns[r];
      int i0 = (ps->nOrdinal == nOrd && r == ps->iRun) ? ps->ich : 0;
      int i1 = (pe2->nOrdinal == nOrd && r == pe2->iRun) ? pe2->ich : pr->cch;
      i0 = chCLAMP(i0, 0, pr->cch);
      i1 = chCLAMP(i1, 0, pr->cch);

      if (pr->bType == MDR_BREAK) {
         Str(&pe->text, L"\r\n");
         Str(&pe->html, L"<br>");
         continue;
      }
      if (pr->bType == MDR_IMAGE) {
         if (!pe->pdoc->pImages[pr->iImage].fBuiltIn)   // not the app's own
            MdStr_Append(&pe->text, pr->pch, pr->cch);
         ImageHtml(pe, pr);
         continue;
      }
      if (i1 <= i0)
         continue;

      MdStr_Append(&pe->text, pr->pch + i0, i1 - i0);

      PCWSTR pszUrl = MdDoc_LinkUrl(pe->pdoc, pr->iLink);
      if (pszUrl != NULL) {
         Str(&pe->html, L"<a href=\"");
         HtmlEsc(&pe->html, pszUrl, lstrlenW(pszUrl));
         Str(&pe->html, L"\">");
      }
      if (pr->wFlags & MDF_BOLD)   Str(&pe->html, L"<strong>");
      if (pr->wFlags & MDF_ITALIC) Str(&pe->html, L"<em>");
      if (pr->wFlags & MDF_STRIKE) Str(&pe->html, L"<del>");
      if (pr->wFlags & MDF_CODE)
         Str(&pe->html, L"<code style=\"font-family:Consolas,monospace;"
            L"background:#eff1f3\">");
      HtmlEsc(&pe->html, pr->pch + i0, i1 - i0);
      if (pr->wFlags & MDF_CODE)   Str(&pe->html, L"</code>");
      if (pr->wFlags & MDF_STRIKE) Str(&pe->html, L"</del>");
      if (pr->wFlags & MDF_ITALIC) Str(&pe->html, L"</em>");
      if (pr->wFlags & MDF_BOLD)   Str(&pe->html, L"</strong>");
      if (pszUrl != NULL)
         Str(&pe->html, L"</a>");
   }

   // No leading blanks in the text (e.g. after an image without text)
   int k = cchText0;
   while (k < pe->text.cch && pe->text.p[k] == L' ')
      k++;
   if (k > cchText0) {
      MoveMemory(pe->text.p + cchText0, pe->text.p + k,
         ((SIZE_T) pe->text.cch - k + 1) * sizeof(WCHAR));
      pe->text.cch -= k - cchText0;
   }
}


static void ExportBlock(PEXPORT pe, PMDBLOCK pb);


static void ExportChildren(PEXPORT pe, PMDBLOCK pFirst) {

   for (PMDBLOCK pb = pFirst; pb != NULL; pb = pb->pNext)
      ExportBlock(pe, pb);
}


// The selection covers some of a cell: a character, an image, or the whole
// of an empty cell (not just the point at its end)
static BOOL CellSelected(PEXPORT pe, PMDBLOCK pCell) {

   MDPOS s, e;
   if (!LeafRange(pe, pCell, &s, &e))
      return(FALSE);
   if (pCell->cRuns == 0)
      return(TRUE);
   int nOrd = pCell->nOrdinal;
   int rFirst = (s.nOrdinal == nOrd) ? chMAX(s.iRun, 0) : 0;
   int rLast = (e.nOrdinal == nOrd) ? chMIN(e.iRun, pCell->cRuns - 1) :
      pCell->cRuns - 1;
   for (int r = rFirst; r <= rLast; r++) {
      PMDRUN pr = &pCell->pRuns[r];
      int i0 = (s.nOrdinal == nOrd && r == s.iRun) ? s.ich : 0;
      int i1 = (e.nOrdinal == nOrd && r == e.iRun) ? e.ich : pr->cch;
      if (pr->bType != MDR_TEXT || chCLAMP(i1, 0, pr->cch) > chMAX(i0, 0))
         return(TRUE);
   }
   return(FALSE);
}


static void ExportTable(PEXPORT pe, PMDBLOCK pTable) {

   static const PCWSTR s_apszAlign[] = { L"left", L"left", L"center", L"right" };

   // A selection that starts and ends in the table and covers one cell is
   // just the text of the cell, without the table
   PMDBLOCK pOnly = NULL;
   int cSelected = 0;
   for (PMDBLOCK pRow = pTable->pFirst; pRow; pRow = pRow->pNext) {
      for (PMDBLOCK pCell = pRow->pFirst; pCell; pCell = pCell->pNext) {
         if (CellSelected(pe, pCell)) {
            pOnly = pCell;
            cSelected++;
         }
      }
   }
   if (cSelected == 0)
      return;
   if (cSelected == 1 && pe->start.nOrdinal >= pTable->nOrdinal &&
      pe->end.nOrdinal <= pTable->nLastOrdinal) {
      MDPOS s, e;
      LeafRange(pe, pOnly, &s, &e);
      TextBreak(pe, FALSE);
      ExportRuns(pe, pOnly, &s, &e);
      return;
   }

   TextBreak(pe, !InTightList(pTable));
   Str(&pe->html, L"<table style=\"border-collapse:collapse\">");
   BOOL fFirstRow = TRUE;
   for (PMDBLOCK pRow = pTable->pFirst; pRow; pRow = pRow->pNext) {
      BOOL fRow = FALSE;
      for (PMDBLOCK pCell = pRow->pFirst; pCell && !fRow; pCell = pCell->pNext)
         fRow = CellSelected(pe, pCell);
      if (!fRow)
         continue;
      if (!fFirstRow)
         Str(&pe->text, L"\r\n");
      fFirstRow = FALSE;
      Str(&pe->html, L"<tr>");
      int c = 0;
      BOOL fCellText = FALSE;     // tabs go only between the selected cells
      for (PMDBLOCK pCell = pRow->pFirst; pCell; pCell = pCell->pNext, c++) {
         WCHAR sz[160];
         PCWSTR pszTag = pRow->fHeader ? L"th" : L"td";
         int nAlign = (pTable->pbAlign != NULL && c < pTable->cCols) ?
            pTable->pbAlign[c] : MDALIGN_NONE;
         StringCchPrintfW(sz, chDIMOF(sz), L"<%s style=\"border:1px solid "
            L"#d0d7de;padding:4px 10px;text-align:%s\">", pszTag,
            s_apszAlign[chCLAMP(nAlign, 0, 3)]);
         Str(&pe->html, sz);
         if (CellSelected(pe, pCell)) {
            MDPOS s, e;
            LeafRange(pe, pCell, &s, &e);
            if (fCellText)
               Str(&pe->text, L"\t");
            fCellText = TRUE;
            ExportRuns(pe, pCell, &s, &e);
         }
         StringCchPrintfW(sz, chDIMOF(sz), L"</%s>", pszTag);
         Str(&pe->html, sz);
      }
      Str(&pe->html, L"</tr>");
   }
   Str(&pe->html, L"</table>");
}


static void ExportBlock(PEXPORT pe, PMDBLOCK pb) {

   MDPOS s, e;
   WCHAR sz[64];

   if (!HasContent(pe, pb))
      return;

   switch (pb->type) {

   case MDB_PARAGRAPH:
   case MDB_HTML:
   case MDB_HEADING: {
      BOOL fTight = InTightList(pb);
      LeafRange(pe, pb, &s, &e);
      TextBreak(pe, !fTight);
      BOOL fTag = (pb->type == MDB_HEADING) || !fTight;
      if (pb->type == MDB_HEADING)
         StringCchPrintfW(sz, chDIMOF(sz), L"h%d", chCLAMP(pb->nLevel, 1, 6));
      else
         StringCchCopyW(sz, chDIMOF(sz), L"p");
      if (fTag) {
         Str(&pe->html, L"<");
         Str(&pe->html, sz);
         Str(&pe->html, L">");
      }
      ExportRuns(pe, pb, &s, &e);
      if (fTag) {
         Str(&pe->html, L"</");
         Str(&pe->html, sz);
         Str(&pe->html, L">");
      }
      break;
   }

   case MDB_CODE: {
      LeafRange(pe, pb, &s, &e);
      int cch = pb->cchText;
      if (cch > 0 && pb->pszText[cch - 1] == L'\n')
         cch--;
      int i0 = (s.nOrdinal == pb->nOrdinal && s.iRun == 0) ? s.ich : 0;
      int i1 = (e.nOrdinal == pb->nOrdinal && e.iRun == 0) ? e.ich : cch;
      i0 = chCLAMP(i0, 0, cch);
      i1 = chCLAMP(i1, 0, cch);
      TextBreak(pe, !InTightList(pb));
      Str(&pe->html, L"<pre style=\"background:#f6f8fa;padding:8px 12px;"
         L"font-family:Consolas,monospace\"><code>");
      for (int i = i0; i < i1; i++) {
         if (pb->pszText[i] == L'\n')
            Str(&pe->text, L"\r\n");
         else
            MdStr_AppendCh(&pe->text, pb->pszText[i]);
      }
      HtmlEsc(&pe->html, pb->pszText + i0, i1 - i0);
      Str(&pe->html, L"</code></pre>");
      break;
   }

   case MDB_HR:
      Str(&pe->html, L"<hr>");
      break;

   case MDB_QUOTE:
      Str(&pe->html, L"<blockquote style=\"border-left:3px solid #d0d7de;"
         L"margin-left:0;padding-left:12px;color:#59636e\">");
      ExportChildren(pe, pb->pFirst);
      Str(&pe->html, L"</blockquote>");
      break;

   case MDB_LIST: {
      if (pb->fOrdered) {
         StringCchPrintfW(sz, chDIMOF(sz), L"<ol start=\"%d\">", pb->nStart);
         Str(&pe->html, sz);
      } else {
         Str(&pe->html, L"<ul>");
      }
      if (pe->nDepth == 0)
         pe->fBlankNext = TRUE;
      pe->nDepth++;
      int n = pb->nStart;
      for (PMDBLOCK pItem = pb->pFirst; pItem; pItem = pItem->pNext, n++) {
         if (!HasContent(pe, pItem))
            continue;
         WCHAR szMarker[16];
         if (pItem->nTask >= 0)
            StringCchCopyW(szMarker, chDIMOF(szMarker),
               pItem->nTask ? L"\x2611 " : L"\x2610 ");
         else if (pb->fOrdered)
            StringCchPrintfW(szMarker, chDIMOF(szMarker), L"%d. ", n);
         else
            StringCchCopyW(szMarker, chDIMOF(szMarker), L"\x2022 ");
         int cIndent = chMIN((pe->nDepth - 1) * 2, 24);
         for (int k = 0; k < cIndent; k++)
            pe->szPrefix[k] = L' ';
         pe->szPrefix[cIndent] = 0;
         StringCchCatW(pe->szPrefix, chDIMOF(pe->szPrefix), szMarker);

         Str(&pe->html, L"<li>");
         if (pItem->nTask >= 0)
            Str(&pe->html, szMarker);
         ExportChildren(pe, pItem->pFirst);
         Str(&pe->html, L"</li>");
         pe->szPrefix[0] = 0;
      }
      pe->nDepth--;
      Str(&pe->html, pb->fOrdered ? L"</ol>" : L"</ul>");
      break;
   }

   case MDB_TABLE:
      ExportTable(pe, pb);
      break;
   }
}


///////////////////////////////////////////////////////////////////////////////


// Markdown source: whole source lines from the first to the last
// selected leaf block
static void ExportSource(PEXPORT pe) {

   PMDDOC pdoc = pe->pdoc;
   int nFirst = INT_MAX, nLast = 0;
   int o0 = chMAX(pe->start.nOrdinal, 0);
   int o1 = chMIN(pe->end.nOrdinal, pdoc->cBlocks - 1);

   // The whole document: the whole file (reference definitions included)
   if (pe->start.nOrdinal <= 0 && pe->start.iRun == 0 && pe->start.ich == 0 &&
      pe->end.nOrdinal == POS_END) {
      nFirst = 1;
      nLast = INT_MAX;
      o1 = -1;
   }

   for (int o = o0; o <= o1; o++) {
      PMDBLOCK pb = pdoc->ppBlocks[o];
      MDPOS s, e;
      if (pb->pFirst != NULL || pb->type == MDB_DOCUMENT)
         continue;
      if (!LeafRange(pe, pb, &s, &e))
         continue;
      nFirst = chMIN(nFirst, pb->nStartLine);
      nLast = chMAX(nLast, pb->nEndLine);
   }
   if (nFirst > nLast)
      return;

   PCWSTR pch = pdoc->pszSource;
   int cch = pdoc->cchSource, nLine = 1;
   for (int i = 0; i < cch && nLine <= nLast; nLine++) {
      int j = i;
      while (j < cch && pch[j] != L'\n' && pch[j] != L'\r')
         j++;
      if (nLine >= nFirst) {
         MdStr_Append(&pe->text, pch + i, j - i);
         Str(&pe->text, L"\r\n");
      }
      if (j < cch && pch[j] == L'\r')
         j++;
      if (j < cch && pch[j] == L'\n')
         j++;
      i = j;
   }
}


///////////////////////////////////////////////////////////////////////////////


static BOOL SetClip(UINT cf, const void* pv, SIZE_T cb) {

   HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, cb);
   if (hg == NULL)
      return(FALSE);
   PVOID p = GlobalLock(hg);
   CopyMemory(p, pv, cb);
   GlobalUnlock(hg);
   if (SetClipboardData(cf, hg) == NULL) {
      GlobalFree(hg);
      return(FALSE);
   }
   return(TRUE);
}


// Builds a CF_HTML ("HTML Format") buffer around a UTF-16 fragment
static PSTR MakeCfHtml(PCWSTR pszFragment, int cch, int* pcb) {

   static const char s_szFmt[] = "Version:0.9\r\nStartHTML:%010d\r\n"
      "EndHTML:%010d\r\nStartFragment:%010d\r\nEndFragment:%010d\r\n";
   static const char s_szPrefix[] = "<html><head><meta charset=\"utf-8\">"
      "</head><body><!--StartFragment-->";
   static const char s_szSuffix[] = "<!--EndFragment--></body></html>";
   char szHeader[256];

   int cbBody = WideCharToMultiByte(CP_UTF8, 0, pszFragment, cch, NULL, 0,
      NULL, NULL);
   StringCbPrintfA(szHeader, sizeof(szHeader), s_szFmt, 0, 0, 0, 0);
   int cbHeader = lstrlenA(szHeader);
   int iStartFrag = cbHeader + (int) sizeof(s_szPrefix) - 1;
   int iEndFrag = iStartFrag + cbBody;
   int iEndHtml = iEndFrag + (int) sizeof(s_szSuffix) - 1;
   StringCbPrintfA(szHeader, sizeof(szHeader), s_szFmt, cbHeader, iEndHtml,
      iStartFrag, iEndFrag);

   PSTR p = (PSTR) HeapAlloc(GetProcessHeap(), 0, (SIZE_T) iEndHtml + 1);
   if (p == NULL)
      return(NULL);
   CopyMemory(p, szHeader, cbHeader);
   CopyMemory(p + cbHeader, s_szPrefix, sizeof(s_szPrefix) - 1);
   WideCharToMultiByte(CP_UTF8, 0, pszFragment, cch, p + iStartFrag, cbBody,
      NULL, NULL);
   CopyMemory(p + iEndFrag, s_szSuffix, sizeof(s_szSuffix) - 1);
   p[iEndHtml] = 0;
   *pcb = iEndHtml + 1;
   return(p);
}


BOOL MdExport_ToClipboard(HWND hwnd, PMDDOC pdoc, const MDPOS* pStart,
   const MDPOS* pEnd, BOOL fMarkdownSource) {

   if (pdoc == NULL || pdoc->pRoot == NULL ||
      MdPos_Compare(pStart, pEnd) >= 0)
      return(FALSE);

   EXPORT ex;
   ZeroMemory(&ex, sizeof(ex));
   ex.pdoc = pdoc;
   ex.start = *pStart;
   ex.end = *pEnd;
   ex.cbImages = CB_IMAGES_MAX;
   MdStr_Init(&ex.text, GetProcessHeap());
   MdStr_Init(&ex.html, GetProcessHeap());

   BOOL fOk = TRUE;
   __try {
      if (fMarkdownSource)
         ExportSource(&ex);
      else
         ExportChildren(&ex, pdoc->pRoot->pFirst);
   }
   __except (EXCEPTION_EXECUTE_HANDLER) {
      fOk = FALSE;
   }

   if (fOk && (ex.text.cch > 0 || ex.html.cch > 0) && OpenClipboard(hwnd)) {
      EmptyClipboard();
      if (ex.text.cch > 0)
         SetClip(CF_UNICODETEXT, ex.text.p,
            ((SIZE_T) ex.text.cch + 1) * sizeof(WCHAR));
      if (!fMarkdownSource && ex.html.cch > 0) {
         int cb = 0;
         PSTR psz = MakeCfHtml(ex.html.p, ex.html.cch, &cb);
         if (psz != NULL) {
            SetClip(RegisterClipboardFormatW(L"HTML Format"), psz, cb);
            HeapFree(GetProcessHeap(), 0, psz);
         }
      }
      CloseClipboard();
   } else {
      fOk = FALSE;
   }
   MdStr_Free(&ex.text);
   MdStr_Free(&ex.html);
   return(fOk);
}


//////////////////////////////// End of File //////////////////////////////////
