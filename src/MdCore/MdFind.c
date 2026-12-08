/******************************************************************************
Module:  MdFind.c
Notices: MD Viewer
Purpose: Find: case-insensitive search of the text as it is displayed (inline
         runs after Markdown processing, code blocks as they are). Every
         leaf block is flattened into one string with a map back to
         document positions; a match never crosses blocks, hard line breaks,
         images or code lines.
******************************************************************************/


#include "MdInt.h"


///////////////////////////////////////////////////////////////////////////////


#define CH_SEPARATOR   0xFFFF        // never in a (folded) query


typedef struct {
   PWSTR    pch;                     // folded text of one block
   int*     piRun;                   // position of every character
   int*     pich;
   int      cch, cchMax;
   PMDRANGE pRanges;
   int      cRanges, cRangesMax;
} FINDCTX, *PFINDCTX;


///////////////////////////////////////////////////////////////////////////////


static BOOL Grow(PVOID* ppv, int* pcMax, int cNeeded, SIZE_T cbElem) {

   if (cNeeded <= *pcMax)
      return(TRUE);
   int cMax = chMAX(cNeeded, chMAX(*pcMax * 2, 256));
   PVOID pv = (*ppv == NULL) ?
      HeapAlloc(GetProcessHeap(), 0, cMax * cbElem) :
      HeapReAlloc(GetProcessHeap(), 0, *ppv, cMax * cbElem);
   if (pv == NULL)
      return(FALSE);
   *ppv = pv;
   *pcMax = cMax;
   return(TRUE);
}


static BOOL TextGrow(PFINDCTX pfc, int cNeeded) {

   int cMax = pfc->cchMax;
   if (!Grow((PVOID*) &pfc->pch, &cMax, cNeeded, sizeof(WCHAR)))
      return(FALSE);
   cMax = pfc->cchMax;
   if (!Grow((PVOID*) &pfc->piRun, &cMax, cNeeded, sizeof(int)))
      return(FALSE);
   cMax = pfc->cchMax;
   if (!Grow((PVOID*) &pfc->pich, &cMax, cNeeded, sizeof(int)))
      return(FALSE);
   pfc->cchMax = cMax;
   return(TRUE);
}


static __inline WCHAR FoldBlank(WCHAR ch) {

   return((ch == L'\t' || ch == 0x00A0 || ch == 0x202F) ? L' ' : ch);
}


static BOOL Append(PFINDCTX pfc, PCWSTR pch, int cch, int iRun, int ichFirst) {

   if (!TextGrow(pfc, pfc->cch + cch))
      return(FALSE);
   for (int i = 0; i < cch; i++) {
      WCHAR ch = pch[i];
      pfc->pch[pfc->cch] = (ch == L'\n') ? CH_SEPARATOR : FoldBlank(ch);
      pfc->piRun[pfc->cch] = iRun;
      pfc->pich[pfc->cch] = ichFirst + i;
      pfc->cch++;
   }
   return(TRUE);
}


static BOOL AppendSeparator(PFINDCTX pfc, int iRun) {

   WCHAR ch = L'\n';
   return(Append(pfc, &ch, 1, iRun, 0));
}


static BOOL IsShown(PMDBLOCK pb) {

   for (; pb != NULL; pb = pb->pParent) {
      if (pb->fHidden)
         return(FALSE);
   }
   return(TRUE);
}


// Flattens the displayed text of a leaf block; FALSE: nothing to search
static BOOL FlattenBlock(PFINDCTX pfc, PMDBLOCK pb) {

   pfc->cch = 0;
   if (!IsShown(pb))
      return(FALSE);

   if (pb->type == MDB_CODE) {
      int cch = pb->cchText;
      if (cch > 0 && pb->pszText[cch - 1] == L'\n')
         cch--;
      if (cch <= 0 || !Append(pfc, pb->pszText, cch, 0, 0))
         return(FALSE);
   } else {
      for (int r = 0; r < pb->cRuns; r++) {
         PMDRUN pr = &pb->pRuns[r];
         BOOL fOk = (pr->bType == MDR_TEXT) ?
            Append(pfc, pr->pch, pr->cch, r, 0) : AppendSeparator(pfc, r);
         if (!fOk)
            return(FALSE);
      }
   }
   if (pfc->cch == 0)
      return(FALSE);
   CharLowerBuffW(pfc->pch, pfc->cch);
   return(TRUE);
}


static BOOL AddMatch(PFINDCTX pfc, int nOrdinal, int i, int cch) {

   if (!Grow((PVOID*) &pfc->pRanges, &pfc->cRangesMax, pfc->cRanges + 1,
      sizeof(MDRANGE)))
      return(FALSE);
   PMDRANGE pr = &pfc->pRanges[pfc->cRanges++];
   int iLast = i + cch - 1;
   pr->posStart.nOrdinal = nOrdinal;
   pr->posStart.iRun = pfc->piRun[i];
   pr->posStart.ich = pfc->pich[i];
   pr->posEnd.nOrdinal = nOrdinal;
   pr->posEnd.iRun = pfc->piRun[iLast];
   pr->posEnd.ich = pfc->pich[iLast] + 1;
   return(TRUE);
}


///////////////////////////////////////////////////////////////////////////////


int MdDoc_Find(PMDDOC pdoc, PCWSTR pszQuery, PMDRANGE* ppRanges) {

   *ppRanges = NULL;
   int cchQuery = (pszQuery != NULL) ? lstrlenW(pszQuery) : 0;
   if (pdoc == NULL || cchQuery == 0)
      return(0);

   PWSTR pszFold = (PWSTR) HeapAlloc(GetProcessHeap(), 0,
      ((SIZE_T) cchQuery + 1) * sizeof(WCHAR));
   if (pszFold == NULL)
      return(0);
   for (int i = 0; i < cchQuery; i++)
      pszFold[i] = (pszQuery[i] == CH_SEPARATOR) ? L'?' :
         FoldBlank(pszQuery[i]);
   pszFold[cchQuery] = 0;
   CharLowerBuffW(pszFold, cchQuery);

   FINDCTX fc;
   ZeroMemory(&fc, sizeof(fc));
   BOOL fFull = FALSE;
   for (int o = 0; o < pdoc->cBlocks && !fFull; o++) {
      PMDBLOCK pb = pdoc->ppBlocks[o];
      if (pb == NULL || (pb->type != MDB_CODE && pb->cRuns == 0) ||
         !FlattenBlock(&fc, pb))
         continue;
      for (int i = 0; i + cchQuery <= fc.cch; ) {
         if (fc.pch[i] == pszFold[0] &&
            memcmp(fc.pch + i, pszFold, cchQuery * sizeof(WCHAR)) == 0) {
            if (fc.cRanges >= MDFIND_MAX || !AddMatch(&fc, o, i, cchQuery)) {
               fFull = TRUE;
               break;
            }
            i += cchQuery;
         } else {
            i++;
         }
      }
   }

   HeapFree(GetProcessHeap(), 0, pszFold);
   if (fc.pch   != NULL) HeapFree(GetProcessHeap(), 0, fc.pch);
   if (fc.piRun != NULL) HeapFree(GetProcessHeap(), 0, fc.piRun);
   if (fc.pich  != NULL) HeapFree(GetProcessHeap(), 0, fc.pich);
   *ppRanges = fc.pRanges;
   return(fc.cRanges);
}


//////////////////////////////// End of File //////////////////////////////////
