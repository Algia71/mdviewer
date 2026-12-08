/******************************************************************************
Module:  MdInline.c
Notices: MD Viewer
Purpose: Inline Markdown parser: emphasis (CommonMark delimiter algorithm),
         GFM strikethrough, code spans, links, images, autolinks, bare URLs,
         entities, escapes and a small useful subset of inline HTML.
         Produces a flat array of MDRUN for each block.
******************************************************************************/


#include "MdInt.h"


///////////////////////////////////////////////////////////////////////////////


#define N_TEXT        0
#define N_SOFT        1
#define N_HARD        2
#define N_IMAGE       3
#define N_HTML        4        // inline HTML style/link toggle

#define NF_NOMERGE    0x01
#define NF_CODE       0x02

#define HTML_LINKOPEN    0x10000
#define HTML_LINKCLOSE   0x20000


typedef struct {
   BYTE  bType;
   BYTE  bNodeFlags;
   WORD  wFlags;
   int   iLink;
   int   iImage;
   int   ich, cch;            // text in the pool
   int   iPrev, iNext;
   int   nHtml;
} NODE;

typedef struct {
   int   iNode;
   WCHAR ch;
   int   cDelims, cOrig;
   BOOL  fCanOpen, fCanClose;
   int   iPrev, iNext;
} DELIM;

typedef struct {
   int   iNode;
   int   iPrev;
   int   iDelimPrev;
   int   ichAfter;
   BOOL  fImage, fActive;
} BRACKET;

typedef struct {
   PMDDOC   pdoc;
   HANDLE   hheap;
   PCWSTR   pch;
   int      cch;
   int      i;
   MDSTR    pool;
   NODE*    pNodes;     int cNodes, cNodesMax;
   int      iFirst, iLast;
   DELIM*   pDelims;    int cDelims, cDelimsMax;
   int      iDelimTop;
   BRACKET* pBrackets;  int cBrackets, cBracketsMax;
   int      iBracketTop;
} INLINE, *PINLINE;


///////////////////////////////////////////////////////////////////////////////
// Link syntax helpers (shared with reference definitions)


static int SkipWs(PCWSTR pch, int cch, int i) {

   while (i < cch && (pch[i] == L' ' || pch[i] == L'\n'))
      i++;
   return(i);
}


// Skips spaces and at most one line ending
static int SkipWsOneNl(PCWSTR pch, int cch, int i) {

   while (i < cch && pch[i] == L' ')
      i++;
   if (i < cch && pch[i] == L'\n') {
      i++;
      while (i < cch && pch[i] == L' ')
         i++;
   }
   return(i);
}


// pch[i] == '['. Returns the index of the closing ']' or -1
int Md_ScanLinkLabel(PCWSTR pch, int cch, int i) {

   BOOL fNonBlank = FALSE;
   for (int j = i + 1; j < cch && j - i <= 1000; j++) {
      WCHAR c = pch[j];
      if (c == L'\\' && j + 1 < cch) {
         j++;
         fNonBlank = TRUE;
      } else if (c == L'[') {
         return(-1);
      } else if (c == L']') {
         return(fNonBlank ? j : -1);
      } else if (c != L' ' && c != L'\n') {
         fNonBlank = TRUE;
      }
   }
   return(-1);
}


static BOOL ParseLinkDest(PMDDOC pdoc, PCWSTR pch, int cch, int i,
   int* piEnd, PWSTR* ppszUrl) {

   MDSTR s;
   MdStr_Init(&s, pdoc->hheap);

   if (i < cch && pch[i] == L'<') {
      int j = i + 1;
      while (j < cch && pch[j] != L'>' && pch[j] != L'\n' && pch[j] != L'<') {
         if (pch[j] == L'\\' && j + 1 < cch && Md_IsAsciiPunct(pch[j + 1]))
            j += 2;
         else
            j++;
      }
      if (j >= cch || pch[j] != L'>')
         return(FALSE);
      Md_AppendUnescaped(&s, pch + i + 1, j - i - 1);
      *piEnd = j + 1;
   } else {
      int j = i, nParen = 0;
      while (j < cch) {
         WCHAR c = pch[j];
         if (c == L'\\' && j + 1 < cch && Md_IsAsciiPunct(pch[j + 1])) {
            j += 2;
         } else if (c == L'(') {
            if (++nParen > 32)
               return(FALSE);
            j++;
         } else if (c == L')') {
            if (nParen == 0)
               break;
            nParen--;
            j++;
         } else if (c <= L' ') {
            break;
         } else {
            j++;
         }
      }
      if (j == i || nParen != 0)
         return(FALSE);
      Md_AppendUnescaped(&s, pch + i, j - i);
      *piEnd = j;
   }
   *ppszUrl = (s.p != NULL) ? s.p : Md_StrDup(pdoc->hheap, L"", 0);
   return(TRUE);
}


static BOOL ParseLinkTitle(PCWSTR pch, int cch, int i, int* piEnd) {

   if (i >= cch)
      return(FALSE);
   WCHAR c = pch[i], chClose;
   if (c == L'"' || c == L'\'')
      chClose = c;
   else if (c == L'(')
      chClose = L')';
   else
      return(FALSE);
   for (int j = i + 1; j < cch; j++) {
      if (pch[j] == L'\\' && j + 1 < cch) {
         j++;
      } else if (pch[j] == chClose) {
         *piEnd = j + 1;
         return(TRUE);
      } else if (c == L'(' && pch[j] == L'(') {
         return(FALSE);
      } else if (pch[j] == L'\n' && j + 1 < cch &&
         (pch[j + 1] == L'\n' || Md_IsBlank(pch + j + 1, 0))) {
         int k = j + 1;
         while (k < cch && pch[k] == L' ')
            k++;
         if (k >= cch || pch[k] == L'\n')
            return(FALSE);     // titles cannot contain a blank line
      }
   }
   return(FALSE);
}


// pch[i] == '('. Parses "(dest "title")"
static BOOL ParseInlineLinkTail(PMDDOC pdoc, PCWSTR pch, int cch, int i,
   int* piEnd, PWSTR* ppszUrl) {

   int j = SkipWs(pch, cch, i + 1);
   if (j < cch && pch[j] == L')') {
      *ppszUrl = Md_StrDup(pdoc->hheap, L"", 0);
      *piEnd = j + 1;
      return(TRUE);
   }
   int jd;
   if (!ParseLinkDest(pdoc, pch, cch, j, &jd, ppszUrl))
      return(FALSE);
   int k = SkipWs(pch, cch, jd);
   if (k > jd && k < cch && Md_InSet(pch[k], L"\"'(")) {
      int kt;
      if (!ParseLinkTitle(pch, cch, k, &kt))
         return(FALSE);
      k = SkipWs(pch, cch, kt);
   }
   if (k < cch && pch[k] == L')') {
      *piEnd = k + 1;
      return(TRUE);
   }
   return(FALSE);
}


// Parses reference definitions at the start of a paragraph.
// Returns the number of characters they occupy.
int Md_ParseRefDefs(PMDDOC pdoc, PCWSTR pch, int cch) {

   int iDone = 0;
   if (pch == NULL)
      return(0);

   for (;;) {
      int i = iDone;
      while (i < cch && pch[i] == L' ')
         i++;
      if (i >= cch || pch[i] != L'[')
         break;
      int iLabelEnd = Md_ScanLinkLabel(pch, cch, i);
      if (iLabelEnd < 0 || iLabelEnd + 1 >= cch || pch[iLabelEnd + 1] != L':')
         break;
      PCWSTR pchLabel = pch + i + 1;
      int cchLabel = iLabelEnd - i - 1;

      i = SkipWsOneNl(pch, cch, iLabelEnd + 2);
      PWSTR pszUrl;
      int iDest;
      if (!ParseLinkDest(pdoc, pch, cch, i, &iDest, &pszUrl))
         break;

      // Optional title, then only spaces up to the end of the line
      int iAfter = -1;
      int j = SkipWsOneNl(pch, cch, iDest);
      if (j > iDest) {
         int jt;
         if (ParseLinkTitle(pch, cch, j, &jt)) {
            int k = jt;
            while (k < cch && pch[k] == L' ')
               k++;
            if (k >= cch || pch[k] == L'\n')
               iAfter = k;
         }
      }
      if (iAfter < 0) {
         int k = iDest;
         while (k < cch && pch[k] == L' ')
            k++;
         if (!(k >= cch || pch[k] == L'\n'))
            break;
         iAfter = k;
      }
      if (iAfter < cch && pch[iAfter] == L'\n')
         iAfter++;

      Md_AddRef(pdoc, pchLabel, cchLabel, pszUrl);
      iDone = iAfter;
   }
   return(iDone);
}


// Pixels of an <img> width or height ("40", "40px"); 0 if absent, a
// percentage or out of range
static int HtmlPixels(PCWSTR psz) {

   int n = 0;
   if (psz == NULL || wcschr(psz, L'%') != NULL)
      return(0);
   while (*psz == L' ')
      psz++;
   for (; *psz >= L'0' && *psz <= L'9'; psz++) {
      n = n * 10 + (*psz - L'0');
      if (n > 4096)
         return(0);
   }
   return(n);
}


///////////////////////////////////////////////////////////////////////////////
// Node list


static int NewNode(PINLINE pin, BYTE bType) {

   Md_Grow(pin->hheap, (PVOID*) &pin->pNodes, &pin->cNodesMax,
      pin->cNodes + 1, sizeof(NODE));
   int n = pin->cNodes++;
   NODE* pn = &pin->pNodes[n];
   ZeroMemory(pn, sizeof(*pn));
   pn->bType = bType;
   pn->iLink = -1;
   pn->iImage = -1;
   pn->iNext = -1;
   pn->iPrev = pin->iLast;
   if (pin->iLast >= 0)
      pin->pNodes[pin->iLast].iNext = n;
   else
      pin->iFirst = n;
   pin->iLast = n;
   return(n);
}


static void RemoveNode(PINLINE pin, int n) {

   NODE* pn = &pin->pNodes[n];
   if (pn->iPrev >= 0)
      pin->pNodes[pn->iPrev].iNext = pn->iNext;
   else
      pin->iFirst = pn->iNext;
   if (pn->iNext >= 0)
      pin->pNodes[pn->iNext].iPrev = pn->iPrev;
   else
      pin->iLast = pn->iPrev;
   pn->iPrev = pn->iNext = -1;
}


static int AddText(PINLINE pin, PCWSTR pch, int cch, BOOL fNoMerge) {

   if (cch <= 0)
      return(-1);
   if (!fNoMerge && pin->iLast >= 0) {
      NODE* pl = &pin->pNodes[pin->iLast];
      if (pl->bType == N_TEXT && pl->bNodeFlags == 0 && pl->iLink < 0 &&
         pl->ich + pl->cch == pin->pool.cch) {
         MdStr_Append(&pin->pool, pch, cch);
         pl->cch += cch;
         return(pin->iLast);
      }
   }
   int n = NewNode(pin, N_TEXT);
   pin->pNodes[n].ich = pin->pool.cch;
   pin->pNodes[n].cch = cch;
   if (fNoMerge)
      pin->pNodes[n].bNodeFlags |= NF_NOMERGE;
   MdStr_Append(&pin->pool, pch, cch);
   return(n);
}


static int AddLinkText(PINLINE pin, PCWSTR pch, int cch, PCWSTR pszUrl) {

   int iLink = Md_AddLink(pin->pdoc, pszUrl);
   int n = AddText(pin, pch, cch, TRUE);
   if (n >= 0)
      pin->pNodes[n].iLink = iLink;
   return(n);
}


///////////////////////////////////////////////////////////////////////////////
// Delimiter and bracket stacks


static void PushDelim(PINLINE pin, int iNode, WCHAR ch, int n, BOOL fOpen,
   BOOL fClose) {

   Md_Grow(pin->hheap, (PVOID*) &pin->pDelims, &pin->cDelimsMax,
      pin->cDelims + 1, sizeof(DELIM));
   int d = pin->cDelims++;
   DELIM* pd = &pin->pDelims[d];
   pd->iNode = iNode;
   pd->ch = ch;
   pd->cDelims = pd->cOrig = n;
   pd->fCanOpen = fOpen;
   pd->fCanClose = fClose;
   pd->iPrev = pin->iDelimTop;
   pd->iNext = -1;
   if (pin->iDelimTop >= 0)
      pin->pDelims[pin->iDelimTop].iNext = d;
   pin->iDelimTop = d;
}


static void RemoveDelim(PINLINE pin, int d) {

   DELIM* pd = &pin->pDelims[d];
   if (pd->iPrev >= 0)
      pin->pDelims[pd->iPrev].iNext = pd->iNext;
   if (pd->iNext >= 0)
      pin->pDelims[pd->iNext].iPrev = pd->iPrev;
   else
      pin->iDelimTop = pd->iPrev;
}


static void PushBracket(PINLINE pin, int iNode, BOOL fImage) {

   Md_Grow(pin->hheap, (PVOID*) &pin->pBrackets, &pin->cBracketsMax,
      pin->cBrackets + 1, sizeof(BRACKET));
   int b = pin->cBrackets++;
   BRACKET* pb = &pin->pBrackets[b];
   pb->iNode = iNode;
   pb->iPrev = pin->iBracketTop;
   pb->iDelimPrev = pin->iDelimTop;
   pb->ichAfter = pin->i;
   pb->fImage = fImage;
   pb->fActive = TRUE;
   pin->iBracketTop = b;
}


static void ApplyFlag(PINLINE pin, int iFrom, int iTo, WORD wFlag) {

   for (int n = pin->pNodes[iFrom].iNext; n >= 0 && n != iTo;
      n = pin->pNodes[n].iNext)
      pin->pNodes[n].wFlags |= wFlag;
}


// CommonMark "process emphasis" over the delimiters above iBottom
static void ProcessEmphasis(PINLINE pin, int iBottom) {

   int aiOpenersBottom[3][2][3];
   for (int a = 0; a < 3; a++)
      for (int b = 0; b < 2; b++)
         for (int c = 0; c < 3; c++)
            aiOpenersBottom[a][b][c] = iBottom;

   int iCloser = pin->iDelimTop;
   if (iCloser == iBottom) {
      iCloser = -1;
   } else {
      while (iCloser >= 0 && pin->pDelims[iCloser].iPrev != iBottom)
         iCloser = pin->pDelims[iCloser].iPrev;
   }

   while (iCloser >= 0) {
      DELIM* pc = &pin->pDelims[iCloser];
      if (!pc->fCanClose) {
         iCloser = pc->iNext;
         continue;
      }
      int iKind = (pc->ch == L'*') ? 0 : (pc->ch == L'_') ? 1 : 2;
      int* piBottom = &aiOpenersBottom[iKind][pc->fCanOpen ? 1 : 0]
         [pc->cOrig % 3];

      BOOL fFound = FALSE;
      int iOpener = pc->iPrev;
      while (iOpener >= 0 && iOpener != iBottom && iOpener != *piBottom) {
         DELIM* po = &pin->pDelims[iOpener];
         BOOL fOdd = (pc->fCanOpen || po->fCanClose) && (pc->cOrig % 3 != 0) &&
            ((po->cOrig + pc->cOrig) % 3 == 0);
         if (po->ch == pc->ch && po->fCanOpen && !fOdd) {
            fFound = TRUE;
            break;
         }
         iOpener = po->iPrev;
      }

      int iOldCloser = iCloser;
      if (fFound && pc->ch == L'~' &&
         pin->pDelims[iOpener].cDelims != pc->cDelims)
         fFound = FALSE;

      if (fFound) {
         DELIM* po = &pin->pDelims[iOpener];
         int nUse;
         WORD wFlag;
         if (pc->ch == L'~') {
            nUse = pc->cDelims;
            wFlag = MDF_STRIKE;
         } else {
            nUse = (pc->cDelims >= 2 && po->cDelims >= 2) ? 2 : 1;
            wFlag = (nUse == 2) ? MDF_BOLD : MDF_ITALIC;
         }
         po->cDelims -= nUse;
         pc->cDelims -= nUse;
         pin->pNodes[po->iNode].cch -= nUse;
         pin->pNodes[pc->iNode].cch -= nUse;
         ApplyFlag(pin, po->iNode, pc->iNode, wFlag);

         // Remove the delimiters between opener and closer
         for (int d = po->iNext; d >= 0 && d != iCloser; ) {
            int dNext = pin->pDelims[d].iNext;
            RemoveDelim(pin, d);
            d = dNext;
         }
         if (po->cDelims == 0) {
            RemoveNode(pin, po->iNode);
            RemoveDelim(pin, iOpener);
         }
         if (pc->cDelims == 0) {
            int iNext = pc->iNext;
            RemoveNode(pin, pc->iNode);
            RemoveDelim(pin, iCloser);
            iCloser = iNext;
         }
      } else {
         iCloser = pc->iNext;
         *piBottom = pin->pDelims[iOldCloser].iPrev;
         if (!pin->pDelims[iOldCloser].fCanOpen)
            RemoveDelim(pin, iOldCloser);
      }
   }

   while (pin->iDelimTop >= 0 && pin->iDelimTop != iBottom)
      RemoveDelim(pin, pin->iDelimTop);
}


///////////////////////////////////////////////////////////////////////////////
// Inline constructs


static void ParseNewline(PINLINE pin) {

   int nSpaces = 0;
   for (int k = pin->i - 1; k >= 0 && pin->pch[k] == L' '; k--)
      nSpaces++;
   if (pin->iLast >= 0) {
      NODE* pl = &pin->pNodes[pin->iLast];
      if (pl->bType == N_TEXT && !(pl->bNodeFlags & NF_CODE)) {
         while (pl->cch > 0 && pin->pool.p[pl->ich + pl->cch - 1] == L' ')
            pl->cch--;
      }
   }
   NewNode(pin, (BYTE) ((nSpaces >= 2) ? N_HARD : N_SOFT));
   pin->i++;
   while (pin->i < pin->cch && pin->pch[pin->i] == L' ')
      pin->i++;
}


static void ParseBackslash(PINLINE pin) {

   pin->i++;
   if (pin->i < pin->cch) {
      WCHAR c = pin->pch[pin->i];
      if (c == L'\n') {
         NewNode(pin, N_HARD);
         pin->i++;
         while (pin->i < pin->cch && pin->pch[pin->i] == L' ')
            pin->i++;
         return;
      }
      if (Md_IsAsciiPunct(c)) {
         AddText(pin, pin->pch + pin->i, 1, FALSE);
         pin->i++;
         return;
      }
   }
   AddText(pin, L"\\", 1, FALSE);
}


static void ParseBackticks(PINLINE pin) {

   PCWSTR pch = pin->pch;
   int iStart = pin->i, i = pin->i;
   while (i < pin->cch && pch[i] == L'`')
      i++;
   int n = i - iStart;

   for (int j = i; j < pin->cch; ) {
      if (pch[j] != L'`') {
         j++;
         continue;
      }
      int k = j;
      while (k < pin->cch && pch[k] == L'`')
         k++;
      if (k - j == n) {
         int s = i, e = j;
         BOOL fAllSpace = TRUE;
         for (int m = s; m < e && fAllSpace; m++)
            fAllSpace = (pch[m] == L' ' || pch[m] == L'\n');
         if (!fAllSpace && e - s >= 2 && (pch[s] == L' ' || pch[s] == L'\n') &&
            (pch[e - 1] == L' ' || pch[e - 1] == L'\n')) {
            s++;
            e--;
         }
         int nd = NewNode(pin, N_TEXT);
         pin->pNodes[nd].ich = pin->pool.cch;
         pin->pNodes[nd].cch = e - s;
         pin->pNodes[nd].wFlags = MDF_CODE;
         pin->pNodes[nd].bNodeFlags = NF_NOMERGE | NF_CODE;
         for (int m = s; m < e; m++)
            MdStr_AppendCh(&pin->pool, (pch[m] == L'\n') ? L' ' : pch[m]);
         pin->i = k;
         return;
      }
      j = k;
   }
   AddText(pin, pch + iStart, n, FALSE);
   pin->i = i;
}


static void ParseDelims(PINLINE pin, WCHAR c) {

   int iStart = pin->i, i = pin->i;
   while (i < pin->cch && pin->pch[i] == c)
      i++;
   int n = i - iStart;

   WCHAR chBefore = (iStart > 0) ? pin->pch[iStart - 1] : L'\n';
   WCHAR chAfter = (i < pin->cch) ? pin->pch[i] : L'\n';
   BOOL fWsBefore = Md_IsUnicodeWs(chBefore), fWsAfter = Md_IsUnicodeWs(chAfter);
   BOOL fPBefore = Md_IsPunct(chBefore), fPAfter = Md_IsPunct(chAfter);
   BOOL fLeft = !fWsAfter && (!fPAfter || fWsBefore || fPBefore);
   BOOL fRight = !fWsBefore && (!fPBefore || fWsAfter || fPAfter);
   BOOL fOpen, fClose;
   if (c == L'_') {
      fOpen = fLeft && (!fRight || fPBefore);
      fClose = fRight && (!fLeft || fPAfter);
   } else {
      fOpen = fLeft;
      fClose = fRight;
   }

   int iNode = AddText(pin, pin->pch + iStart, n, TRUE);
   pin->i = i;
   if ((fOpen || fClose) && !(c == L'~' && n > 2))
      PushDelim(pin, iNode, c, n, fOpen, fClose);
}


static void ParseCloseBracket(PINLINE pin) {

   int ichClose = pin->i;
   pin->i++;
   int b = pin->iBracketTop;
   if (b < 0) {
      AddText(pin, L"]", 1, FALSE);
      return;
   }
   BRACKET br = pin->pBrackets[b];
   if (!br.fActive) {
      pin->iBracketTop = br.iPrev;
      AddText(pin, L"]", 1, FALSE);
      return;
   }

   PCWSTR pch = pin->pch;
   int cch = pin->cch, iAfter = pin->i;
   PWSTR pszUrl = NULL;
   PCWSTR pszRefUrl = NULL;
   BOOL fMatched = FALSE;

   // Inline link: [text](dest "title")
   if (iAfter < cch && pch[iAfter] == L'(') {
      int iEnd;
      if (ParseInlineLinkTail(pin->pdoc, pch, cch, iAfter, &iEnd, &pszUrl)) {
         fMatched = TRUE;
         pin->i = iEnd;
      }
   }

   // Reference link: [text][label], [text][] or [text]
   if (!fMatched) {
      PCWSTR pchLabel = pch + br.ichAfter;
      int cchLabel = ichClose - br.ichAfter;
      int iConsume = iAfter;
      BOOL fFull = FALSE;
      if (iAfter + 1 < cch && pch[iAfter] == L'[' && pch[iAfter + 1] == L']') {
         iConsume = iAfter + 2;
      } else if (iAfter < cch && pch[iAfter] == L'[') {
         int iLabelEnd = Md_ScanLinkLabel(pch, cch, iAfter);
         if (iLabelEnd > 0) {
            pchLabel = pch + iAfter + 1;
            cchLabel = iLabelEnd - iAfter - 1;
            iConsume = iLabelEnd + 1;
            fFull = TRUE;
         }
      }
      UNREFERENCED_PARAMETER(fFull);
      if (cchLabel > 0 && cchLabel <= 999 &&
         Md_LookupRef(pin->pdoc, pchLabel, cchLabel, &pszRefUrl)) {
         fMatched = TRUE;
         pszUrl = (PWSTR) pszRefUrl;
         pin->i = iConsume;
      }
   }

   if (!fMatched) {
      pin->iBracketTop = br.iPrev;
      pin->i = iAfter;
      AddText(pin, L"]", 1, FALSE);
      return;
   }

   ProcessEmphasis(pin, br.iDelimPrev);

   if (br.fImage) {
      MDSTR alt;
      MdStr_Init(&alt, pin->hheap);
      for (int n = pin->pNodes[br.iNode].iNext; n >= 0;
         n = pin->pNodes[n].iNext) {
         NODE* pn = &pin->pNodes[n];
         if (pn->bType == N_TEXT || pn->bType == N_IMAGE)
            MdStr_Append(&alt, pin->pool.p + pn->ich, pn->cch);
         else if (pn->bType == N_SOFT || pn->bType == N_HARD)
            MdStr_AppendCh(&alt, L' ');
      }
      for (int n = br.iNode; n >= 0; ) {
         int nNext = pin->pNodes[n].iNext;
         RemoveNode(pin, n);
         n = nNext;
      }
      int nImg = NewNode(pin, N_IMAGE);
      pin->pNodes[nImg].iImage = Md_AddImage(pin->pdoc, pszUrl);
      pin->pNodes[nImg].ich = pin->pool.cch;
      pin->pNodes[nImg].cch = alt.cch;
      pin->pNodes[nImg].bNodeFlags = NF_NOMERGE;
      MdStr_Append(&pin->pool, alt.p, alt.cch);
      MdStr_Free(&alt);
   } else {
      int iLink = Md_AddLink(pin->pdoc, pszUrl);
      for (int n = pin->pNodes[br.iNode].iNext; n >= 0;
         n = pin->pNodes[n].iNext)
         pin->pNodes[n].iLink = iLink;
      RemoveNode(pin, br.iNode);
      // No links inside links: deactivate earlier link openers
      for (int k = br.iPrev; k >= 0; k = pin->pBrackets[k].iPrev) {
         if (!pin->pBrackets[k].fImage)
            pin->pBrackets[k].fActive = FALSE;
      }
   }
   pin->iBracketTop = br.iPrev;
}


static BOOL ParseAutolink(PINLINE pin) {

   PCWSTR p = pin->pch + pin->i;
   int n = pin->cch - pin->i;

   // <scheme:...>
   int j = 1;
   if (j < n && Md_IsAsciiAlpha(p[j])) {
      j++;
      while (j < n && (Md_IsAsciiAlnum(p[j]) || Md_InSet(p[j], L"+.-")))
         j++;
      int cchScheme = j - 1;
      if (chINRANGE(2, cchScheme, 32) && j < n && p[j] == L':') {
         j++;
         while (j < n && p[j] != L'>' && p[j] != L'<' && p[j] > L' ')
            j++;
         if (j < n && p[j] == L'>') {
            AddLinkText(pin, p + 1, j - 1, Md_StrDup(pin->hheap, p + 1, j - 1));
            pin->i += j + 1;
            return(TRUE);
         }
      }
   }

   // <user@example.com>
   j = 1;
   while (j < n && (Md_IsAsciiAlnum(p[j]) ||
      Md_InSet(p[j], L".!#$%&'*+/=?^_`{|}~-")))
      j++;
   if (j > 1 && j < n && p[j] == L'@') {
      int k = j + 1, iDomain = j + 1;
      while (k < n && (Md_IsAsciiAlnum(p[k]) || p[k] == L'-' || p[k] == L'.'))
         k++;
      if (k > iDomain && k < n && p[k] == L'>') {
         MDSTR s;
         MdStr_Init(&s, pin->hheap);
         MdStr_Append(&s, L"mailto:", 7);
         MdStr_Append(&s, p + 1, k - 1);
         AddLinkText(pin, p + 1, k - 1, s.p);
         pin->i += k + 1;
         return(TRUE);
      }
   }
   return(FALSE);
}


static BOOL ParseHtml(PINLINE pin) {

   HTMLTAG tag;
   PCWSTR pchTag = pin->pch + pin->i;
   int cchTag = Md_ScanHtmlTag(pchTag, pin->cch - pin->i, &tag);
   if (cchTag == 0)
      return(FALSE);
   pin->i += cchTag;
   if (tag.nKind != HTK_OPEN && tag.nKind != HTK_CLOSE)
      return(TRUE);        // comments and declarations are dropped

   BOOL fClose = (tag.nKind == HTK_CLOSE);
   if (Md_TagIs(&tag, L"br")) {
      NewNode(pin, N_HARD);
      return(TRUE);
   }
   if (Md_TagIs(&tag, L"img")) {
      if (!fClose) {
         PWSTR pszSrc = Md_HtmlAttr(pin->hheap, pchTag, cchTag, L"src");
         PWSTR pszAlt = Md_HtmlAttr(pin->hheap, pchTag, cchTag, L"alt");
         int n = NewNode(pin, N_IMAGE);
         pin->pNodes[n].iImage = Md_AddImage(pin->pdoc, pszSrc);
         PMDIMAGE pimg = &pin->pdoc->pImages[pin->pNodes[n].iImage];
         pimg->cxWant = HtmlPixels(Md_HtmlAttr(pin->hheap, pchTag, cchTag,
            L"width"));
         pimg->cyWant = HtmlPixels(Md_HtmlAttr(pin->hheap, pchTag, cchTag,
            L"height"));
         PWSTR pszAlign = Md_HtmlAttr(pin->hheap, pchTag, cchTag, L"align");
         pimg->fMiddle = (pszAlign != NULL &&
            (lstrcmpiW(pszAlign, L"middle") == 0 ||
            lstrcmpiW(pszAlign, L"absmiddle") == 0));
         pin->pNodes[n].ich = pin->pool.cch;
         pin->pNodes[n].bNodeFlags = NF_NOMERGE;
         if (pszAlt != NULL) {
            pin->pNodes[n].cch = lstrlenW(pszAlt);
            MdStr_Append(&pin->pool, pszAlt, pin->pNodes[n].cch);
         }
      }
      return(TRUE);
   }

   WORD wStyle = 0;
   if (Md_TagIs(&tag, L"b") || Md_TagIs(&tag, L"strong"))
      wStyle = MDF_BOLD;
   else if (Md_TagIs(&tag, L"i") || Md_TagIs(&tag, L"em"))
      wStyle = MDF_ITALIC;
   else if (Md_TagIs(&tag, L"s") || Md_TagIs(&tag, L"del") ||
      Md_TagIs(&tag, L"strike"))
      wStyle = MDF_STRIKE;
   else if (Md_TagIs(&tag, L"code") || Md_TagIs(&tag, L"kbd") ||
      Md_TagIs(&tag, L"tt") || Md_TagIs(&tag, L"samp"))
      wStyle = MDF_CODE;

   if (wStyle != 0) {
      int n = NewNode(pin, N_HTML);
      pin->pNodes[n].nHtml = fClose ? -(int) wStyle : (int) wStyle;
   } else if (Md_TagIs(&tag, L"a")) {
      int n;
      if (fClose) {
         n = NewNode(pin, N_HTML);
         pin->pNodes[n].nHtml = HTML_LINKCLOSE;
      } else {
         PWSTR pszHref = Md_HtmlAttr(pin->hheap, pchTag, cchTag, L"href");
         int iLink = (pszHref != NULL) ? Md_AddLink(pin->pdoc, pszHref) : -1;
         n = NewNode(pin, N_HTML);
         pin->pNodes[n].nHtml = HTML_LINKOPEN;
         pin->pNodes[n].iLink = iLink;
      }
   }
   return(TRUE);
}


static void ParseEntity(PINLINE pin) {

   WCHAR sz[2];
   int cchOut = 0;
   int n = Md_DecodeEntity(pin->pch + pin->i, pin->cch - pin->i, sz, &cchOut);
   if (n > 0) {
      AddText(pin, sz, cchOut, FALSE);
      pin->i += n;
   } else {
      AddText(pin, L"&", 1, FALSE);
      pin->i++;
   }
}


// GFM extended autolinks: www.x.y, http://..., https://...
static int ScanBareUrl(PCWSTR p, int n) {

   int iDomain;
   if (Md_StartsWithI(p, n, L"https://"))
      iDomain = 8;
   else if (Md_StartsWithI(p, n, L"http://"))
      iDomain = 7;
   else if (Md_StartsWithI(p, n, L"www."))
      iDomain = 4;
   else
      return(0);

   int e = iDomain;
   while (e < n && !Md_IsUnicodeWs(p[e]) && p[e] != L'<')
      e++;
   for (;;) {
      if (e <= iDomain)
         return(0);
      WCHAR c = p[e - 1];
      if (Md_InSet(c, L"?!.,:*_~'\"")) {
         e--;
         continue;
      }
      if (c == L')') {
         int nOpen = 0, nClose = 0;
         for (int k = 0; k < e; k++) {
            if (p[k] == L'(') nOpen++;
            else if (p[k] == L')') nClose++;
         }
         if (nClose > nOpen) {
            e--;
            continue;
         }
      }
      if (c == L';') {
         int k = e - 2;
         while (k >= iDomain && Md_IsAsciiAlnum(p[k]))
            k--;
         if (k >= iDomain && p[k] == L'&') {
            e = k;
            continue;
         }
      }
      break;
   }
   int d = iDomain;
   while (d < e && (Md_IsAsciiAlnum(p[d]) || Md_InSet(p[d], L"-_.") ||
      p[d] > 127))
      d++;
   return((d > iDomain) ? e : 0);
}


static BOOL IsSpecial(WCHAR c) {

   return(Md_InSet(c, L"\n\\`*_~[!]<&"));
}


static void ParseText(PINLINE pin) {

   PCWSTR pch = pin->pch;
   int iStart = pin->i, i = pin->i;
   while (i < pin->cch && !IsSpecial(pch[i])) {
      WCHAR c = pch[i];
      if (Md_InSet(c, L"hHwW") &&
         (i == 0 || Md_InSet(pch[i - 1], L" \n(*_~\"'"))) {
         int cchUrl = ScanBareUrl(pch + i, pin->cch - i);
         if (cchUrl > 0) {
            AddText(pin, pch + iStart, i - iStart, FALSE);
            MDSTR s;
            MdStr_Init(&s, pin->hheap);
            if (c == L'w' || c == L'W')
               MdStr_Append(&s, L"http://", 7);
            MdStr_Append(&s, pch + i, cchUrl);
            AddLinkText(pin, pch + i, cchUrl, s.p);
            pin->i = i + cchUrl;
            return;
         }
      }
      i++;
   }
   if (i == iStart)
      i++;
   AddText(pin, pch + iStart, i - iStart, FALSE);
   pin->i = i;
}


static void ParseOne(PINLINE pin) {

   WCHAR c = pin->pch[pin->i];
   switch (c) {
   case L'\n':
      ParseNewline(pin);
      break;
   case L'\\':
      ParseBackslash(pin);
      break;
   case L'`':
      ParseBackticks(pin);
      break;
   case L'*':
   case L'_':
   case L'~':
      ParseDelims(pin, c);
      break;
   case L'[':
      pin->i++;
      PushBracket(pin, AddText(pin, L"[", 1, TRUE), FALSE);
      break;
   case L'!':
      if (pin->i + 1 < pin->cch && pin->pch[pin->i + 1] == L'[') {
         pin->i += 2;
         PushBracket(pin, AddText(pin, L"![", 2, TRUE), TRUE);
      } else {
         AddText(pin, L"!", 1, FALSE);
         pin->i++;
      }
      break;
   case L']':
      ParseCloseBracket(pin);
      break;
   case L'<':
      if (!ParseAutolink(pin) && !ParseHtml(pin)) {
         AddText(pin, L"<", 1, FALSE);
         pin->i++;
      }
      break;
   case L'&':
      ParseEntity(pin);
      break;
   default:
      ParseText(pin);
      break;
   }
}


///////////////////////////////////////////////////////////////////////////////
// Flatten the node list into runs, merging equal styles and collapsing
// white space (outside code).


static void BuildRuns(PINLINE pin, PMDBLOCK pb) {

   HANDLE hheap = pin->pdoc->hheap;
   MDSTR text;
   MdStr_Init(&text, hheap);
   PMDRUN pRuns = (PMDRUN) Md_Alloc(hheap, ((SIZE_T) pin->cNodes + 1) *
      sizeof(MDRUN));
   int* pich = (int*) Md_Alloc(hheap, ((SIZE_T) pin->cNodes + 1) * sizeof(int));
   int cRuns = 0;
   int anStyle[4] = { 0 };
   int aiLinkStack[16], cLinkStack = 0;
   WCHAR chPrev = L' ';      // drops leading spaces

   for (int n = pin->iFirst; n >= 0; n = pin->pNodes[n].iNext) {
      NODE* pn = &pin->pNodes[n];

      if (pn->bType == N_HTML) {
         if (pn->nHtml == HTML_LINKOPEN) {
            if (cLinkStack < chDIMOF(aiLinkStack))
               aiLinkStack[cLinkStack++] = pn->iLink;
         } else if (pn->nHtml == HTML_LINKCLOSE) {
            if (cLinkStack > 0)
               cLinkStack--;
         } else {
            int nStyle = (pn->nHtml > 0) ? pn->nHtml : -pn->nHtml;
            int k = (nStyle == MDF_BOLD) ? 0 : (nStyle == MDF_ITALIC) ? 1 :
               (nStyle == MDF_STRIKE) ? 2 : 3;
            anStyle[k] += (pn->nHtml > 0) ? 1 : -1;
            if (anStyle[k] < 0)
               anStyle[k] = 0;
         }
         continue;
      }

      WORD wFlags = pn->wFlags;
      if (anStyle[0]) wFlags |= MDF_BOLD;
      if (anStyle[1]) wFlags |= MDF_ITALIC;
      if (anStyle[2]) wFlags |= MDF_STRIKE;
      if (anStyle[3]) wFlags |= MDF_CODE;
      int iLink = pn->iLink;
      if (iLink < 0 && cLinkStack > 0)
         iLink = aiLinkStack[cLinkStack - 1];

      if (pn->bType == N_HARD) {
         // Drop trailing spaces before the break
         if (cRuns > 0 && pRuns[cRuns - 1].bType == MDR_TEXT &&
            !(pRuns[cRuns - 1].wFlags & MDF_CODE)) {
            while (pRuns[cRuns - 1].cch > 0 &&
               text.p[pich[cRuns - 1] + pRuns[cRuns - 1].cch - 1] == L' ') {
               pRuns[cRuns - 1].cch--;
               text.cch--;
            }
         }
         pRuns[cRuns].bType = MDR_BREAK;
         pRuns[cRuns].iLink = -1;
         pich[cRuns] = text.cch;
         cRuns++;
         chPrev = L' ';
         continue;
      }

      if (pn->bType == N_IMAGE) {
         pRuns[cRuns].bType = MDR_IMAGE;
         pRuns[cRuns].wFlags = wFlags;
         pRuns[cRuns].iLink = iLink;
         pRuns[cRuns].iImage = pn->iImage;
         pich[cRuns] = text.cch;
         MdStr_Append(&text, pin->pool.p + pn->ich, pn->cch);
         pRuns[cRuns].cch = pn->cch;
         cRuns++;
         chPrev = L'x';
         continue;
      }

      PCWSTR pch = (pn->bType == N_SOFT) ? L" " : pin->pool.p + pn->ich;
      int cch = (pn->bType == N_SOFT) ? 1 : pn->cch;
      if (cch <= 0)
         continue;

      BOOL fCode = (wFlags & MDF_CODE) != 0;
      PMDRUN pr = (cRuns > 0) ? &pRuns[cRuns - 1] : NULL;
      if (pr == NULL || pr->bType != MDR_TEXT || pr->wFlags != wFlags ||
         pr->iLink != iLink || pich[cRuns - 1] + pr->cch != text.cch) {
         pr = &pRuns[cRuns];
         pr->bType = MDR_TEXT;
         pr->wFlags = wFlags;
         pr->iLink = iLink;
         pr->iImage = -1;
         pich[cRuns] = text.cch;
         cRuns++;
      }
      for (int k = 0; k < cch; k++) {
         WCHAR c = pch[k];
         if (!fCode && c == L' ' && chPrev == L' ')
            continue;
         MdStr_AppendCh(&text, c);
         pr->cch++;
         chPrev = fCode ? L'x' : c;
      }
   }

   // Trim trailing spaces and drop empty text runs
   while (cRuns > 0 && pRuns[cRuns - 1].bType == MDR_TEXT &&
      !(pRuns[cRuns - 1].wFlags & MDF_CODE)) {
      PMDRUN pr = &pRuns[cRuns - 1];
      while (pr->cch > 0 && text.p[pich[cRuns - 1] + pr->cch - 1] == L' ')
         pr->cch--;
      if (pr->cch > 0)
         break;
      cRuns--;
   }
   int cOut = 0;
   for (int r = 0; r < cRuns; r++) {
      if (pRuns[r].bType == MDR_TEXT && pRuns[r].cch == 0)
         continue;
      pRuns[cOut] = pRuns[r];
      pich[cOut] = pich[r];
      cOut++;
   }
   for (int r = 0; r < cOut; r++)
      pRuns[r].pch = (text.p != NULL) ? text.p + pich[r] : L"";

   Md_Free(hheap, pich);
   pb->pRuns = pRuns;
   pb->cRuns = cOut;
}


///////////////////////////////////////////////////////////////////////////////


void Md_ParseInlines(PMDDOC pdoc, PMDBLOCK pb, PCWSTR pch, int cch) {

   INLINE in;
   ZeroMemory(&in, sizeof(in));
   in.pdoc = pdoc;
   in.hheap = pdoc->hheap;
   in.pch = (pch != NULL) ? pch : L"";
   in.cch = (pch != NULL) ? cch : 0;
   in.iFirst = in.iLast = in.iDelimTop = in.iBracketTop = -1;
   MdStr_Init(&in.pool, in.hheap);

   while (in.cch > 0 && Md_IsUnicodeWs(in.pch[in.cch - 1]) &&
      in.pch[in.cch - 1] != 0x00A0)
      in.cch--;
   while (in.i < in.cch && in.pch[in.i] == L' ')
      in.i++;

   while (in.i < in.cch)
      ParseOne(&in);
   ProcessEmphasis(&in, -1);
   BuildRuns(&in, pb);

   MdStr_Free(&in.pool);
   Md_Free(in.hheap, in.pNodes);
   Md_Free(in.hheap, in.pDelims);
   Md_Free(in.hheap, in.pBrackets);
}


//////////////////////////////// End of File //////////////////////////////////
