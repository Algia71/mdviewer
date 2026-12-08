/******************************************************************************
Module:  MdBlock.c
Notices: MD Viewer
Purpose: Block-level Markdown parser (CommonMark, plus GFM tables and task
         lists). Lines are fed one at a time into a tree of open containers,
         following the reference CommonMark algorithm; inline content is
         parsed afterwards (see MdInline.c).
******************************************************************************/


#include "MdInt.h"


///////////////////////////////////////////////////////////////////////////////


#define MAX_NESTING   32       // deepest container nesting we accept


typedef struct {
   PMDDOC   pdoc;
   HANDLE   hheap;
   PMDBLOCK pRoot, pTip, pOldTip, pLastMatched;
   BOOL     fAllClosed;
   PCWSTR   pch;               // current line: tabs expanded, no EOL
   int      cch;
   int      iOffset, iNextNonspace, nIndent;
   BOOL     fBlank, fIndented;
   int      nLine;             // 1-based
} PARSER, *PPARSER;

typedef int (*PFNSTART)(PPARSER pp, PMDBLOCK pContainer);


///////////////////////////////////////////////////////////////////////////////


static __inline WCHAR Peek(PPARSER pp, int i) {

   return((i >= 0 && i < pp->cch) ? pp->pch[i] : 0);
}


static void FindNextNonspace(PPARSER pp) {

   int i = pp->iOffset;
   while (i < pp->cch && pp->pch[i] == L' ')
      i++;
   pp->iNextNonspace = i;
   pp->nIndent = i - pp->iOffset;
   pp->fBlank = (i >= pp->cch);
   pp->fIndented = (pp->nIndent >= 4);
}


static __inline void AdvanceOffset(PPARSER pp, int n) {

   pp->iOffset = chMIN(pp->iOffset + n, pp->cch);
}


static __inline void AdvanceNextNonspace(PPARSER pp) {

   pp->iOffset = pp->iNextNonspace;
}


///////////////////////////////////////////////////////////////////////////////


static PMDBLOCK NewBlock(PPARSER pp, MDBLOCKTYPE type) {

   PMDBLOCK pb = (PMDBLOCK) Md_Alloc(pp->hheap, sizeof(MDBLOCK));
   pb->type = type;
   pb->fOpen = TRUE;
   pb->nStartLine = pb->nEndLine = pp->nLine;
   pb->nTask = -1;
   return(pb);
}


static void AppendChild(PMDBLOCK pParent, PMDBLOCK pb) {

   pb->pParent = pParent;
   pb->pPrev = pParent->pLast;
   if (pParent->pLast != NULL)
      pParent->pLast->pNext = pb;
   else
      pParent->pFirst = pb;
   pParent->pLast = pb;
}


static void Unlink(PMDBLOCK pb) {

   PMDBLOCK pParent = pb->pParent;
   if (pb->pPrev != NULL)
      pb->pPrev->pNext = pb->pNext;
   else if (pParent != NULL)
      pParent->pFirst = pb->pNext;
   if (pb->pNext != NULL)
      pb->pNext->pPrev = pb->pPrev;
   else if (pParent != NULL)
      pParent->pLast = pb->pPrev;
   pb->pParent = pb->pPrev = pb->pNext = NULL;
}


static void AppendText(PPARSER pp, PMDBLOCK pb, PCWSTR pch, int cch) {

   if (pb->cchText + cch + 2 > pb->cchTextMax) {
      int cchNew = chMAX(pb->cchTextMax * 2, pb->cchText + cch + 2);
      cchNew = chMAX(cchNew, 80);
      pb->pszText = (PWSTR) Md_ReAlloc(pp->hheap, pb->pszText,
         cchNew * sizeof(WCHAR));
      pb->cchTextMax = cchNew;
   }
   if (cch > 0)
      CopyMemory(pb->pszText + pb->cchText, pch, cch * sizeof(WCHAR));
   pb->cchText += cch;
   pb->pszText[pb->cchText] = 0;
}


static void AddLine(PPARSER pp) {

   AppendText(pp, pp->pTip, pp->pch + pp->iOffset, pp->cch - pp->iOffset);
   AppendText(pp, pp->pTip, L"\n", 1);
   pp->pTip->nEndLine = pp->nLine;
}


static BOOL CanContain(MDBLOCKTYPE parent, MDBLOCKTYPE child) {

   switch (parent) {
   case MDB_DOCUMENT:
   case MDB_QUOTE:
   case MDB_ITEM:
      return(child != MDB_ITEM);
   case MDB_LIST:
      return(child == MDB_ITEM);
   default:
      return(FALSE);
   }
}


static int Depth(PMDBLOCK pb) {

   int n = 0;
   for (; pb != NULL; pb = pb->pParent)
      n++;
   return(n);
}


///////////////////////////////////////////////////////////////////////////////


static BOOL EndsWithBlankLine(PMDBLOCK pb) {

   while (pb != NULL) {
      if (pb->fLastLineBlank)
         return(TRUE);
      if (pb->type == MDB_LIST || pb->type == MDB_ITEM)
         pb = pb->pLast;
      else
         break;
   }
   return(FALSE);
}


static void Finalize(PPARSER pp, PMDBLOCK pb) {

   PMDBLOCK pAbove = pb->pParent;
   pb->fOpen = FALSE;

   switch (pb->type) {

   case MDB_PARAGRAPH: {
      int cchRef = Md_ParseRefDefs(pp->pdoc, pb->pszText, pb->cchText);
      if (cchRef > 0) {
         MoveMemory(pb->pszText, pb->pszText + cchRef,
            (pb->cchText - cchRef + 1) * sizeof(WCHAR));
         pb->cchText -= cchRef;
      }
      if (Md_IsBlank(pb->pszText, pb->cchText))
         Unlink(pb);
      break;
   }

   case MDB_CODE:
      if (!pb->fFenced && pb->pszText != NULL) {
         // Strip trailing blank lines
         int cch = pb->cchText;
         while (cch > 0) {
            int iEol = cch - 1;
            int j = iEol;
            while (j > 0 && pb->pszText[j - 1] != L'\n')
               j--;
            if (Md_IsBlank(pb->pszText + j, iEol - j))
               cch = j;
            else
               break;
         }
         pb->cchText = cch;
         pb->pszText[cch] = 0;
      }
      break;

   case MDB_LIST:
      pb->fTight = TRUE;
      for (PMDBLOCK pItem = pb->pFirst; pItem && pb->fTight;
         pItem = pItem->pNext) {
         if (EndsWithBlankLine(pItem) && pItem->pNext != NULL) {
            pb->fTight = FALSE;
            break;
         }
         for (PMDBLOCK pSub = pItem->pFirst; pSub; pSub = pSub->pNext) {
            if (EndsWithBlankLine(pSub) &&
               (pItem->pNext != NULL || pSub->pNext != NULL)) {
               pb->fTight = FALSE;
               break;
            }
         }
      }
      break;
   }
   pp->pTip = pAbove;
}


static PMDBLOCK AddChild(PPARSER pp, MDBLOCKTYPE type) {

   while (!CanContain(pp->pTip->type, type))
      Finalize(pp, pp->pTip);
   PMDBLOCK pb = NewBlock(pp, type);
   AppendChild(pp->pTip, pb);
   pp->pTip = pb;
   return(pb);
}


static void CloseUnmatchedBlocks(PPARSER pp) {

   if (!pp->fAllClosed) {
      while (pp->pOldTip != pp->pLastMatched) {
         PMDBLOCK pParent = pp->pOldTip->pParent;
         Finalize(pp, pp->pOldTip);
         pp->pOldTip = pParent;
      }
      pp->fAllClosed = TRUE;
   }
}


///////////////////////////////////////////////////////////////////////////////
// HTML blocks (CommonMark 4.6)


static const PCWSTR s_apszType1[] = {
   L"script", L"pre", L"style", L"textarea"
};

static const PCWSTR s_apszType6[] = {
   L"address", L"article", L"aside", L"base", L"basefont", L"blockquote",
   L"body", L"caption", L"center", L"col", L"colgroup", L"dd", L"details",
   L"dialog", L"dir", L"div", L"dl", L"dt", L"fieldset", L"figcaption",
   L"figure", L"footer", L"form", L"frame", L"frameset", L"h1", L"h2", L"h3",
   L"h4", L"h5", L"h6", L"head", L"header", L"hr", L"html", L"iframe",
   L"legend", L"li", L"link", L"main", L"menu", L"menuitem", L"nav",
   L"noframes", L"ol", L"optgroup", L"option", L"p", L"param", L"search",
   L"section", L"summary", L"table", L"tbody", L"td", L"tfoot", L"th",
   L"thead", L"title", L"tr", L"track", L"ul"
};


static BOOL FindI(PCWSTR p, int n, PCWSTR pszSeq) {

   int cchSeq = lstrlenW(pszSeq);
   for (int i = 0; i + cchSeq <= n; i++) {
      if (CompareStringOrdinal(p + i, cchSeq, pszSeq, cchSeq, TRUE) ==
         CSTR_EQUAL)
         return(TRUE);
   }
   return(FALSE);
}


static int HtmlBlockStart(PCWSTR p, int n, BOOL fAllow7) {

   if (n < 2 || p[0] != L'<')
      return(0);

   for (int k = 0; k < chDIMOF(s_apszType1); k++) {
      int c = lstrlenW(s_apszType1[k]);
      if (n >= c + 1 && CompareStringOrdinal(p + 1, c, s_apszType1[k], c,
         TRUE) == CSTR_EQUAL) {
         WCHAR x = (c + 1 < n) ? p[c + 1] : 0;
         if (x == 0 || x == L' ' || x == L'>')
            return(1);
      }
   }
   if (Md_StartsWithI(p, n, L"<!--"))
      return(2);
   if (p[1] == L'?')
      return(3);
   if (n >= 3 && p[1] == L'!' && Md_IsAsciiAlpha(p[2]))
      return(4);
   if (Md_StartsWithI(p, n, L"<![CDATA["))
      return(5);

   int j = 1;
   if (j < n && p[j] == L'/')
      j++;
   int iName = j;
   while (j < n && Md_IsAsciiAlnum(p[j]))
      j++;
   int cchName = j - iName;
   if (cchName > 0) {
      WCHAR x = (j < n) ? p[j] : 0;
      if (x == 0 || x == L' ' || x == L'>' ||
         (x == L'/' && j + 1 < n && p[j + 1] == L'>')) {
         for (int k = 0; k < chDIMOF(s_apszType6); k++) {
            if (lstrlenW(s_apszType6[k]) == cchName &&
               CompareStringOrdinal(p + iName, cchName, s_apszType6[k],
                  cchName, TRUE) == CSTR_EQUAL)
               return(6);
         }
      }
   }

   if (fAllow7) {
      HTMLTAG tag;
      int cchTag = Md_ScanHtmlTag(p, n, &tag);
      if (cchTag > 0 && (tag.nKind == HTK_OPEN || tag.nKind == HTK_CLOSE) &&
         !Md_TagIs(&tag, L"script") && !Md_TagIs(&tag, L"style") &&
         !Md_TagIs(&tag, L"pre") && !Md_TagIs(&tag, L"textarea") &&
         Md_IsBlank(p + cchTag, n - cchTag))
         return(7);
   }
   return(0);
}


static BOOL HtmlBlockEnds(int nType, PCWSTR p, int n) {

   switch (nType) {
   case 1:
      return(FindI(p, n, L"</script>") || FindI(p, n, L"</pre>") ||
         FindI(p, n, L"</style>") || FindI(p, n, L"</textarea>"));
   case 2: return(FindI(p, n, L"-->"));
   case 3: return(FindI(p, n, L"?>"));
   case 4: return(FindI(p, n, L">"));
   case 5: return(FindI(p, n, L"]]>"));
   }
   return(FALSE);
}


///////////////////////////////////////////////////////////////////////////////
// Continuation of open blocks: 0 = matched, 1 = not matched, 2 = consumed


static int Continue(PPARSER pp, PMDBLOCK pb) {

   switch (pb->type) {

   case MDB_QUOTE:
      if (!pp->fIndented && Peek(pp, pp->iNextNonspace) == L'>') {
         AdvanceNextNonspace(pp);
         AdvanceOffset(pp, 1);
         if (Peek(pp, pp->iOffset) == L' ')
            AdvanceOffset(pp, 1);
         return(0);
      }
      return(1);

   case MDB_ITEM:
      if (pp->fBlank) {
         if (pb->pFirst == NULL)
            return(1);     // a blank line after an empty item ends it
         AdvanceNextNonspace(pp);
      } else if (pp->nIndent >= pb->nMarkerOffset + pb->nPadding) {
         AdvanceOffset(pp, pb->nMarkerOffset + pb->nPadding);
      } else {
         return(1);
      }
      return(0);

   case MDB_HEADING:
   case MDB_HR:
      return(1);

   case MDB_CODE:
      if (pb->fFenced) {
         int i = pp->iNextNonspace;
         if (!pp->fIndented && Peek(pp, i) == pb->chFence) {
            int n = 0;
            while (Peek(pp, i) == pb->chFence) {
               n++;
               i++;
            }
            while (Peek(pp, i) == L' ')
               i++;
            if (n >= pb->cchFence && i >= pp->cch) {
               pb->nEndLine = pp->nLine;
               Finalize(pp, pb);
               return(2);
            }
         }
         for (int k = pb->nFenceOffset; k > 0 && Peek(pp, pp->iOffset) == L' ';
            k--)
            AdvanceOffset(pp, 1);
      } else {
         if (pp->nIndent >= 4)
            AdvanceOffset(pp, 4);
         else if (pp->fBlank)
            AdvanceNextNonspace(pp);
         else
            return(1);
      }
      return(0);

   case MDB_HTML:
      return((pp->fBlank && (pb->nHtmlType == 6 || pb->nHtmlType == 7)) ?
         1 : 0);

   case MDB_PARAGRAPH:
   case MDB_TABLE:
      return(pp->fBlank ? 1 : 0);

   default:
      return(0);
   }
}


///////////////////////////////////////////////////////////////////////////////
// GFM tables


static BOOL IsEscaped(PCWSTR pch, int iStart, int i) {

   int n = 0;
   for (int k = i - 1; k >= iStart && pch[k] == L'\\'; k--)
      n++;
   return((n & 1) != 0);
}


// Splits a row into cells; creates them under pRow when pRow != NULL
static int SplitRow(PPARSER pp, PCWSTR pch, int cch, PMDBLOCK pRow,
   int cCols) {

   int s = 0, e = cch;
   while (s < e && pch[s] == L' ')
      s++;
   while (e > s && pch[e - 1] == L' ')
      e--;
   if (s < e && pch[s] == L'|')
      s++;
   if (e > s && pch[e - 1] == L'|' && !IsEscaped(pch, s, e - 1))
      e--;

   int cCells = 0, iCell = s;
   for (int i = s; i <= e; i++) {
      if (i < e && !(pch[i] == L'|' && !IsEscaped(pch, s, i)))
         continue;
      if (pRow != NULL && cCells < cCols) {
         PMDBLOCK pCell = NewBlock(pp, MDB_CELL);
         pCell->fOpen = FALSE;
         pCell->nStartLine = pCell->nEndLine = pRow->nStartLine;
         int a = iCell, b = i;
         while (a < b && pch[a] == L' ')
            a++;
         while (b > a && pch[b - 1] == L' ')
            b--;
         for (int k = a; k < b; k++) {
            if (pch[k] == L'\\' && k + 1 < b && pch[k + 1] == L'|')
               continue;
            AppendText(pp, pCell, pch + k, 1);
         }
         AppendChild(pRow, pCell);
      }
      cCells++;
      iCell = i + 1;
   }

   if (pRow != NULL) {
      for (int cMade = chMIN(cCells, cCols); cMade < cCols; cMade++) {
         PMDBLOCK pCell = NewBlock(pp, MDB_CELL);
         pCell->fOpen = FALSE;
         pCell->nStartLine = pCell->nEndLine = pRow->nStartLine;
         AppendChild(pRow, pCell);
      }
   }
   return(cCells);
}


static void AddTableRow(PPARSER pp, PMDBLOCK pTable, PCWSTR pch, int cch,
   BOOL fHeader, int nLine) {

   PMDBLOCK pRow = NewBlock(pp, MDB_ROW);
   pRow->fOpen = FALSE;
   pRow->fHeader = fHeader;
   pRow->nStartLine = pRow->nEndLine = nLine;
   AppendChild(pTable, pRow);
   SplitRow(pp, pch, cch, pRow, pTable->cCols);
   pTable->nEndLine = nLine;
}


// The current line is a delimiter row under a one-line header?
static BOOL TryTable(PPARSER pp, PMDBLOCK pPara) {

   PCWSTR p = pp->pch;
   int n = pp->cch, i = pp->iNextNonspace, cCols = 0;
   BYTE abAlign[128];
   BOOL fPipe = FALSE;

   if (i < n && p[i] == L'|') {
      fPipe = TRUE;
      i++;
   }
   for (;;) {
      while (i < n && p[i] == L' ')
         i++;
      if (i >= n)
         break;
      BOOL fLeft = FALSE, fRight = FALSE;
      int nDash = 0;
      if (p[i] == L':') {
         fLeft = TRUE;
         i++;
      }
      while (i < n && p[i] == L'-') {
         nDash++;
         i++;
      }
      if (nDash == 0)
         return(FALSE);
      if (i < n && p[i] == L':') {
         fRight = TRUE;
         i++;
      }
      while (i < n && p[i] == L' ')
         i++;
      if (cCols >= chDIMOF(abAlign))
         return(FALSE);
      abAlign[cCols++] = (BYTE) ((fLeft && fRight) ? MDALIGN_CENTER :
         fRight ? MDALIGN_RIGHT : fLeft ? MDALIGN_LEFT : MDALIGN_NONE);
      if (i >= n)
         break;
      if (p[i] != L'|')
         return(FALSE);
      fPipe = TRUE;
      i++;
   }
   if (!fPipe || cCols == 0)
      return(FALSE);

   // The header row is the last line of the paragraph
   PWSTR psz = pPara->pszText;
   int cch = pPara->cchText;
   if (psz == NULL || cch == 0)
      return(FALSE);
   int e = cch;
   if (psz[e - 1] == L'\n')
      e--;
   int s = e;
   while (s > 0 && psz[s - 1] != L'\n')
      s--;
   if (SplitRow(pp, psz + s, e - s, NULL, 0) != cCols)
      return(FALSE);

   CloseUnmatchedBlocks(pp);
   int nHeaderLine = pPara->nEndLine;
   PWSTR pszHeader = Md_StrDup(pp->hheap, psz + s, e - s);
   pPara->cchText = s;
   psz[s] = 0;
   if (Md_IsBlank(psz, s)) {
      pp->pTip = pPara->pParent;
      Unlink(pPara);
   } else {
      pPara->nEndLine = nHeaderLine - 1;
      Finalize(pp, pPara);
   }

   PMDBLOCK pTable = AddChild(pp, MDB_TABLE);
   pTable->nStartLine = nHeaderLine;
   pTable->cCols = cCols;
   pTable->pbAlign = (PBYTE) Md_Alloc(pp->hheap, cCols);
   CopyMemory(pTable->pbAlign, abAlign, cCols);
   AddTableRow(pp, pTable, pszHeader, e - s, TRUE, nHeaderLine);
   pTable->nEndLine = pp->nLine;
   AdvanceOffset(pp, pp->cch - pp->iOffset);
   return(TRUE);
}


///////////////////////////////////////////////////////////////////////////////
// Block starts: 0 = no match, 1 = container started, 2 = leaf started


static int StartQuote(PPARSER pp, PMDBLOCK pContainer) {

   if (!pp->fIndented && Peek(pp, pp->iNextNonspace) == L'>' &&
      Depth(pContainer) < MAX_NESTING) {
      AdvanceNextNonspace(pp);
      AdvanceOffset(pp, 1);
      if (Peek(pp, pp->iOffset) == L' ')
         AdvanceOffset(pp, 1);
      CloseUnmatchedBlocks(pp);
      AddChild(pp, MDB_QUOTE);
      return(1);
   }
   return(0);
}


static int StartAtx(PPARSER pp, PMDBLOCK pContainer) {

   UNREFERENCED_PARAMETER(pContainer);
   int i = pp->iNextNonspace, n = 0;
   if (pp->fIndented || Peek(pp, i) != L'#')
      return(0);
   while (Peek(pp, i) == L'#' && n < 7) {
      i++;
      n++;
   }
   if (n > 6 || !(i >= pp->cch || pp->pch[i] == L' '))
      return(0);

   AdvanceNextNonspace(pp);
   AdvanceOffset(pp, n);
   CloseUnmatchedBlocks(pp);
   PMDBLOCK pb = AddChild(pp, MDB_HEADING);
   pb->nLevel = n;

   PCWSTR pch = pp->pch;
   int s = pp->iOffset, e = pp->cch;
   while (s < e && pch[s] == L' ')
      s++;
   while (e > s && pch[e - 1] == L' ')
      e--;
   int h = e;
   while (h > s && pch[h - 1] == L'#')
      h--;
   if (h < e && (h == s || pch[h - 1] == L' ')) {
      e = h;
      while (e > s && pch[e - 1] == L' ')
         e--;
   }
   AppendText(pp, pb, pch + s, e - s);
   AdvanceOffset(pp, pp->cch - pp->iOffset);
   return(2);
}


static int StartFence(PPARSER pp, PMDBLOCK pContainer) {

   UNREFERENCED_PARAMETER(pContainer);
   int i = pp->iNextNonspace, n = 0;
   WCHAR c = Peek(pp, i);
   if (pp->fIndented || (c != L'`' && c != L'~'))
      return(0);
   while (Peek(pp, i) == c) {
      i++;
      n++;
   }
   if (n < 3)
      return(0);
   if (c == L'`') {
      for (int j = i; j < pp->cch; j++) {
         if (pp->pch[j] == L'`')
            return(0);
      }
   }

   CloseUnmatchedBlocks(pp);
   PMDBLOCK pb = AddChild(pp, MDB_CODE);
   pb->fFenced = TRUE;
   pb->chFence = c;
   pb->cchFence = n;
   pb->nFenceOffset = pp->nIndent;

   int s = i;
   while (s < pp->cch && pp->pch[s] == L' ')
      s++;
   int w = s;
   while (w < pp->cch && pp->pch[w] != L' ' && pp->pch[w] != L'{')
      w++;
   pb->pszLang = Md_StrDup(pp->hheap, pp->pch + s, w - s);
   AdvanceOffset(pp, pp->cch - pp->iOffset);
   return(2);
}


static int StartHtml(PPARSER pp, PMDBLOCK pContainer) {

   if (pp->fIndented || Peek(pp, pp->iNextNonspace) != L'<')
      return(0);
   BOOL fAllow7 = (pContainer->type != MDB_PARAGRAPH) &&
      !(!pp->fAllClosed && !pp->fBlank && pp->pTip->type == MDB_PARAGRAPH);
   int nType = HtmlBlockStart(pp->pch + pp->iNextNonspace,
      pp->cch - pp->iNextNonspace, fAllow7);
   if (nType == 0)
      return(0);
   CloseUnmatchedBlocks(pp);
   PMDBLOCK pb = AddChild(pp, MDB_HTML);
   pb->nHtmlType = nType;
   return(2);
}


static int StartSetextOrTable(PPARSER pp, PMDBLOCK pContainer) {

   if (pp->fIndented || pContainer->type != MDB_PARAGRAPH)
      return(0);
   if (TryTable(pp, pContainer))
      return(2);

   WCHAR c = Peek(pp, pp->iNextNonspace);
   if (c != L'=' && c != L'-')
      return(0);
   int i = pp->iNextNonspace;
   while (Peek(pp, i) == c)
      i++;
   while (Peek(pp, i) == L' ')
      i++;
   if (i < pp->cch)
      return(0);

   CloseUnmatchedBlocks(pp);
   int cchRef = Md_ParseRefDefs(pp->pdoc, pContainer->pszText,
      pContainer->cchText);
   if (cchRef > 0) {
      MoveMemory(pContainer->pszText, pContainer->pszText + cchRef,
         (pContainer->cchText - cchRef + 1) * sizeof(WCHAR));
      pContainer->cchText -= cchRef;
   }
   if (Md_IsBlank(pContainer->pszText, pContainer->cchText))
      return(0);

   pContainer->type = MDB_HEADING;
   pContainer->nLevel = (c == L'=') ? 1 : 2;
   pContainer->nEndLine = pp->nLine;
   while (pContainer->cchText > 0 &&
      Md_IsUnicodeWs(pContainer->pszText[pContainer->cchText - 1]))
      pContainer->pszText[--pContainer->cchText] = 0;
   AdvanceOffset(pp, pp->cch - pp->iOffset);
   return(2);
}


static int StartHr(PPARSER pp, PMDBLOCK pContainer) {

   UNREFERENCED_PARAMETER(pContainer);
   WCHAR c = Peek(pp, pp->iNextNonspace);
   if (pp->fIndented || (c != L'*' && c != L'-' && c != L'_'))
      return(0);
   int n = 0, i;
   for (i = pp->iNextNonspace; i < pp->cch; i++) {
      if (pp->pch[i] == c)
         n++;
      else if (pp->pch[i] != L' ')
         break;
   }
   if (i < pp->cch || n < 3)
      return(0);
   CloseUnmatchedBlocks(pp);
   AddChild(pp, MDB_HR);
   AdvanceOffset(pp, pp->cch - pp->iOffset);
   return(2);
}


typedef struct {
   BOOL  fOrdered;
   int   nStart;
   WCHAR chMarker;
   int   nMarkerOffset, nPadding;
} LISTDATA;


static BOOL ParseListMarker(PPARSER pp, PMDBLOCK pContainer, LISTDATA* pld) {

   if (pp->nIndent >= 4)
      return(FALSE);
   int i = pp->iNextNonspace;
   WCHAR c = Peek(pp, i);
   ZeroMemory(pld, sizeof(*pld));

   if (c == L'*' || c == L'+' || c == L'-') {
      pld->chMarker = c;
      i++;
   } else if (chINRANGE(L'0', c, L'9')) {
      int nDigits = 0, n = 0;
      while (chINRANGE(L'0', Peek(pp, i), L'9') && nDigits < 10) {
         n = n * 10 + (Peek(pp, i) - L'0');
         i++;
         nDigits++;
      }
      WCHAR d = Peek(pp, i);
      if (nDigits > 9 || (d != L'.' && d != L')'))
         return(FALSE);
      if (pContainer->type == MDB_PARAGRAPH && n != 1)
         return(FALSE);
      pld->fOrdered = TRUE;
      pld->nStart = n;
      pld->chMarker = d;
      i++;
   } else {
      return(FALSE);
   }

   WCHAR nx = Peek(pp, i);
   if (nx != 0 && nx != L' ')
      return(FALSE);

   int nSpaces = 0;
   while (nSpaces < 5 && Peek(pp, i + nSpaces) == L' ')
      nSpaces++;
   BOOL fBlankItem = (i + nSpaces >= pp->cch);
   if (pContainer->type == MDB_PARAGRAPH && fBlankItem)
      return(FALSE);

   int cchMarker = i - pp->iNextNonspace;
   pld->nMarkerOffset = pp->nIndent;
   if (nSpaces >= 5 || nSpaces < 1 || fBlankItem) {
      pld->nPadding = cchMarker + 1;
      pp->iOffset = i;
      if (Peek(pp, i) == L' ')
         pp->iOffset++;
   } else {
      pld->nPadding = cchMarker + nSpaces;
      pp->iOffset = i + nSpaces;
   }
   return(TRUE);
}


static int StartListItem(PPARSER pp, PMDBLOCK pContainer) {

   LISTDATA ld;
   if ((pp->fIndented && pContainer->type != MDB_LIST) ||
      Depth(pContainer) >= MAX_NESTING ||
      !ParseListMarker(pp, pContainer, &ld))
      return(0);

   CloseUnmatchedBlocks(pp);
   PMDBLOCK pTip = pp->pTip;
   if (pTip->type != MDB_LIST || pTip->fOrdered != ld.fOrdered ||
      pTip->chMarker != ld.chMarker) {
      PMDBLOCK pList = AddChild(pp, MDB_LIST);
      pList->fOrdered = ld.fOrdered;
      pList->nStart = ld.nStart;
      pList->chMarker = ld.chMarker;
      pList->fTight = TRUE;
   }
   PMDBLOCK pItem = AddChild(pp, MDB_ITEM);
   pItem->fOrdered = ld.fOrdered;
   pItem->nStart = ld.nStart;
   pItem->chMarker = ld.chMarker;
   pItem->nMarkerOffset = ld.nMarkerOffset;
   pItem->nPadding = ld.nPadding;
   return(1);
}


static int StartIndentedCode(PPARSER pp, PMDBLOCK pContainer) {

   UNREFERENCED_PARAMETER(pContainer);
   if (!pp->fIndented || pp->pTip->type == MDB_PARAGRAPH || pp->fBlank)
      return(0);
   AdvanceOffset(pp, 4);
   CloseUnmatchedBlocks(pp);
   AddChild(pp, MDB_CODE);
   return(2);
}


static const PFNSTART s_apfnStarts[] = {
   StartQuote, StartAtx, StartFence, StartHtml, StartSetextOrTable,
   StartHr, StartListItem, StartIndentedCode
};


static BOOL MaybeSpecial(WCHAR c) {

   return(Md_InSet(c, L"#`~*+_=<>-|:") || chINRANGE(L'0', c, L'9'));
}


///////////////////////////////////////////////////////////////////////////////


static void IncorporateLine(PPARSER pp, PCWSTR pch, int cch) {

   PMDBLOCK pContainer = pp->pRoot, pLast;

   pp->pOldTip = pp->pTip;
   pp->pch = pch;
   pp->cch = cch;
   pp->iOffset = 0;
   pp->fBlank = FALSE;

   // 1. Match the open containers
   while ((pLast = pContainer->pLast) != NULL && pLast->fOpen) {
      pContainer = pLast;
      FindNextNonspace(pp);
      int r = Continue(pp, pContainer);
      if (r == 1) {
         pContainer = pContainer->pParent;
         break;
      }
      if (r == 2)
         return;
   }
   pp->fAllClosed = (pContainer == pp->pOldTip);
   pp->pLastMatched = pContainer;

   // 2. Look for new block starts
   BOOL fMatchedLeaf = (pContainer->type == MDB_CODE ||
      pContainer->type == MDB_HTML);
   while (!fMatchedLeaf) {
      FindNextNonspace(pp);
      if (!pp->fIndented && !MaybeSpecial(Peek(pp, pp->iNextNonspace))) {
         AdvanceNextNonspace(pp);
         break;
      }
      int r = 0;
      for (int k = 0; k < chDIMOF(s_apfnStarts) && r == 0; k++)
         r = s_apfnStarts[k](pp, pContainer);
      if (r == 0) {
         AdvanceNextNonspace(pp);
         break;
      }
      pContainer = pp->pTip;
      if (r == 2)
         fMatchedLeaf = TRUE;
   }

   // 3. What remains is text
   if (!pp->fAllClosed && !pp->fBlank &&
      pp->pTip->type == MDB_PARAGRAPH) {
      AddLine(pp);      // lazy paragraph continuation
      return;
   }

   CloseUnmatchedBlocks(pp);
   if (pp->fBlank && pContainer->pLast != NULL)
      pContainer->pLast->fLastLineBlank = TRUE;

   MDBLOCKTYPE t = pContainer->type;
   BOOL fLastLineBlank = pp->fBlank && !(t == MDB_QUOTE ||
      (t == MDB_CODE && pContainer->fFenced) ||
      (t == MDB_ITEM && pContainer->pFirst == NULL &&
         pContainer->nStartLine == pp->nLine));
   for (PMDBLOCK pb = pContainer; pb != NULL; pb = pb->pParent)
      pb->fLastLineBlank = fLastLineBlank;

   if (t == MDB_CODE || t == MDB_HTML) {
      if (!(t == MDB_CODE && pContainer->fFenced &&
         pContainer->nStartLine == pp->nLine))
         AddLine(pp);
      if (t == MDB_HTML && chINRANGE(1, pContainer->nHtmlType, 5) &&
         HtmlBlockEnds(pContainer->nHtmlType, pp->pch + pp->iOffset,
            pp->cch - pp->iOffset))
         Finalize(pp, pContainer);
   } else if (t == MDB_TABLE) {
      if (!pp->fBlank && pp->iOffset < pp->cch)
         AddTableRow(pp, pContainer, pp->pch + pp->iOffset,
            pp->cch - pp->iOffset, FALSE, pp->nLine);
   } else if (t == MDB_PARAGRAPH) {
      if (!pp->fBlank)
         AddLine(pp);      // paragraph continuation line
   } else if (pp->iOffset < pp->cch && !pp->fBlank) {
      AddChild(pp, MDB_PARAGRAPH);
      AdvanceNextNonspace(pp);
      AddLine(pp);
   }
}


///////////////////////////////////////////////////////////////////////////////


// Copies a line expanding tabs (4 columns) and replacing NUL characters
static void ExpandLine(MDSTR* ps, PCWSTR pch, int cch) {

   static const WCHAR s_szSpaces[] = L"    ";
   ps->cch = 0;
   int nCol = 0;
   for (int i = 0; i < cch; i++) {
      WCHAR c = pch[i];
      if (c == L'\t') {
         int n = 4 - (nCol % 4);
         MdStr_Append(ps, s_szSpaces, n);
         nCol += n;
      } else {
         MdStr_AppendCh(ps, (c == 0) ? 0xFFFD : c);
         nCol++;
      }
   }
   if (ps->p == NULL)
      MdStr_Append(ps, L" ", 1);    // ensure a buffer exists
   if (cch == 0)
      ps->cch = 0;
}


// Returns the index of the next line start
static int NextLine(PCWSTR pch, int cch, int i, int* piEol) {

   int j = i;
   while (j < cch && pch[j] != L'\n' && pch[j] != L'\r')
      j++;
   *piEol = j;
   if (j < cch && pch[j] == L'\r')
      j++;
   if (j < cch && pch[j] == L'\n' && (j == *piEol || pch[j - 1] == L'\r'))
      j++;
   return(j);
}


// Skips a YAML front matter block; returns the start of the content
static int SkipFrontMatter(PCWSTR pch, int cch, int* pnLines) {

   int iEol, n = 0;
   *pnLines = 0;
   if (cch < 3 || wcsncmp(pch, L"---", 3) != 0)
      return(0);
   int i = NextLine(pch, cch, 0, &iEol);
   if (!Md_IsBlank(pch + 3, iEol - 3))
      return(0);
   n = 1;
   while (i < cch) {
      int iNext = NextLine(pch, cch, i, &iEol);
      n++;
      int c = iEol - i;
      while (c > 0 && pch[i + c - 1] == L' ')
         c--;
      if ((c == 3 && (wcsncmp(pch + i, L"---", 3) == 0 ||
         wcsncmp(pch + i, L"...", 3) == 0))) {
         *pnLines = n;
         return(iNext);
      }
      i = iNext;
   }
   return(0);
}


PMDBLOCK Md_ParseBlocks(PMDDOC pdoc, PCWSTR pch, int cch) {

   PARSER p;
   ZeroMemory(&p, sizeof(p));
   p.pdoc = pdoc;
   p.hheap = pdoc->hheap;
   p.pRoot = NewBlock(&p, MDB_DOCUMENT);
   p.pTip = p.pRoot;

   MDSTR line;
   MdStr_Init(&line, p.hheap);

   int nSkipped = 0;
   int i = SkipFrontMatter(pch, cch, &nSkipped);
   p.nLine = nSkipped;
   while (i < cch) {
      int iEol;
      int iNext = NextLine(pch, cch, i, &iEol);
      ExpandLine(&line, pch + i, iEol - i);
      p.nLine++;
      IncorporateLine(&p, line.p, line.cch);
      i = iNext;
   }
   while (p.pTip != NULL)
      Finalize(&p, p.pTip);

   MdStr_Free(&line);
   return(p.pRoot);
}


//////////////////////////////// End of File //////////////////////////////////
