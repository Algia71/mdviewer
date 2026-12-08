/******************************************************************************
Module:  MdDoc.c
Notices: MD Viewer
Purpose: Document lifetime, link/image/reference tables and the post-parse
         pass (inline parsing, syntax coloring, heading anchors, ordinals).
******************************************************************************/


#include "MdInt.h"
#include <strsafe.h>


///////////////////////////////////////////////////////////////////////////////


int Md_AddLink(PMDDOC pdoc, PCWSTR pszUrl) {

   Md_Grow(pdoc->hheap, (PVOID*) &pdoc->ppszLinks, &pdoc->cLinksMax,
      pdoc->cLinks + 1, sizeof(PWSTR));
   pdoc->ppszLinks[pdoc->cLinks] = (PWSTR) (pszUrl ? pszUrl : L"");
   return(pdoc->cLinks++);
}


int Md_AddImage(PMDDOC pdoc, PCWSTR pszSrc) {

   Md_Grow(pdoc->hheap, (PVOID*) &pdoc->pImages, &pdoc->cImagesMax,
      pdoc->cImages + 1, sizeof(MDIMAGE));
   PMDIMAGE pimg = &pdoc->pImages[pdoc->cImages];
   ZeroMemory(pimg, sizeof(*pimg));
   pimg->pszSrc = (PWSTR) (pszSrc ? pszSrc : L"");
   return(pdoc->cImages++);
}


PCWSTR MdDoc_LinkUrl(PMDDOC pdoc, int iLink) {

   if (pdoc == NULL || iLink < 0 || iLink >= pdoc->cLinks)
      return(NULL);
   return(pdoc->ppszLinks[iLink]);
}


///////////////////////////////////////////////////////////////////////////////


// Normalizes a reference label: collapse whitespace, trim, case fold
static PWSTR NormalizeLabel(HANDLE hheap, PCWSTR pch, int cch) {

   MDSTR s;
   MdStr_Init(&s, hheap);
   BOOL fSpace = FALSE;
   for (int i = 0; i < cch; i++) {
      WCHAR c = pch[i];
      if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r') {
         fSpace = TRUE;
      } else {
         if (fSpace && s.cch > 0)
            MdStr_AppendCh(&s, L' ');
         fSpace = FALSE;
         MdStr_AppendCh(&s, c);
      }
   }
   if (s.p == NULL)
      return(Md_StrDup(hheap, L"", 0));
   CharLowerBuffW(s.p, s.cch);
   return(s.p);
}


void Md_AddRef(PMDDOC pdoc, PCWSTR pchLabel, int cchLabel, PCWSTR pszUrl) {

   PWSTR pszLabel = NormalizeLabel(pdoc->hheap, pchLabel, cchLabel);
   if (Md_HashFind(&pdoc->hashRefs, pszLabel) != NULL) {
      Md_Free(pdoc->hheap, pszLabel);
      return;     // first definition wins
   }
   Md_Grow(pdoc->hheap, (PVOID*) &pdoc->pRefs, &pdoc->cRefsMax,
      pdoc->cRefs + 1, sizeof(MDREFDEF));
   pdoc->pRefs[pdoc->cRefs].pszLabel = pszLabel;
   pdoc->pRefs[pdoc->cRefs].pszUrl = (PWSTR) pszUrl;
   Md_HashAdd(pdoc->hheap, &pdoc->hashRefs, pszLabel, pdoc->cRefs);
   pdoc->cRefs++;
}


BOOL Md_LookupRef(PMDDOC pdoc, PCWSTR pchLabel, int cchLabel,
   PCWSTR* ppszUrl) {

   if (pdoc->cRefs == 0)
      return(FALSE);
   PWSTR pszLabel = NormalizeLabel(pdoc->hheap, pchLabel, cchLabel);
   int* pi = Md_HashFind(&pdoc->hashRefs, pszLabel);
   if (pi != NULL)
      *ppszUrl = pdoc->pRefs[*pi].pszUrl;
   Md_Free(pdoc->hheap, pszLabel);
   return(pi != NULL);
}


///////////////////////////////////////////////////////////////////////////////


typedef struct {
   MDSTRHASH hash;         // slug -> next suffix to try for it as a base
   int       cBlocksMax;
} SLUGS;


// GitHub-style anchor: lower case, spaces to '-', punctuation removed
static void MakeSlug(PMDDOC pdoc, PMDBLOCK pb, SLUGS* ps) {

   MDSTR s;
   MdStr_Init(&s, pdoc->hheap);
   for (int r = 0; r < pb->cRuns; r++) {
      PMDRUN pr = &pb->pRuns[r];
      if (pr->bType != MDR_TEXT)
         continue;
      for (int i = 0; i < pr->cch; i++) {
         WCHAR c = pr->pch[i];
         if (IsCharAlphaNumericW(c) || c == L'-' || c == L'_')
            MdStr_AppendCh(&s, c);
         else if (c == L' ')
            MdStr_AppendCh(&s, L'-');
      }
   }
   if (s.p == NULL)
      MdStr_Append(&s, L"section", 7);
   CharLowerBuffW(s.p, s.cch);

   // Repeated headings get "-1", "-2"...: the base slug remembers the next
   // suffix, so many equal headings never rescan the ones before them
   int* pnNext = Md_HashFind(&ps->hash, s.p);
   if (pnNext != NULL) {
      int cchBase = s.cch;
      int nSuffix = *pnNext;
      for (;; nSuffix++) {
         WCHAR sz[16];
         StringCchPrintfW(sz, chDIMOF(sz), L"-%d", nSuffix);
         s.cch = cchBase;
         MdStr_Append(&s, sz, lstrlenW(sz));
         if (Md_HashFind(&ps->hash, s.p) == NULL)
            break;
      }
      *pnNext = nSuffix + 1;     // before Md_HashAdd moves the slots
   }
   pb->pszSlug = s.p;
   Md_HashAdd(pdoc->hheap, &ps->hash, s.p, 1);
}


///////////////////////////////////////////////////////////////////////////////


static void ProcessBlock(PMDDOC pdoc, PMDBLOCK pb, SLUGS* ps) {

   Md_Grow(pdoc->hheap, (PVOID*) &pdoc->ppBlocks, &ps->cBlocksMax,
      pdoc->cBlocks + 1, sizeof(PMDBLOCK));
   pdoc->ppBlocks[pdoc->cBlocks] = pb;
   pb->nOrdinal = pdoc->cBlocks++;

   switch (pb->type) {

   case MDB_PARAGRAPH: {
      PCWSTR pch = pb->pszText;
      int cch = pb->cchText;
      PMDBLOCK pItem = pb->pParent;
      if (pItem != NULL && pItem->type == MDB_ITEM && pItem->pFirst == pb &&
         cch >= 3 && pch[0] == L'[' && pch[2] == L']' &&
         (pch[1] == L' ' || pch[1] == L'x' || pch[1] == L'X') &&
         (cch == 3 || pch[3] == L' ' || pch[3] == L'\n')) {
         pItem->nTask = (pch[1] == L' ') ? 0 : 1;
         pch += 3;
         cch -= 3;
      }
      Md_ParseInlines(pdoc, pb, pch, cch);
      break;
   }

   case MDB_HEADING:
      Md_ParseInlines(pdoc, pb, pb->pszText, pb->cchText);
      MakeSlug(pdoc, pb, ps);
      break;

   case MDB_CELL:
      Md_ParseInlines(pdoc, pb, pb->pszText, pb->cchText);
      break;

   case MDB_HTML:
      if (pb->nHtmlType == 2 || pb->nHtmlType == 6 || pb->nHtmlType == 7)
         Md_ParseInlines(pdoc, pb, pb->pszText, pb->cchText);
      pb->fHidden = (pb->cRuns == 0);
      break;

   case MDB_CODE:
      Md_Highlight(pdoc, pb);
      break;
   }

   for (PMDBLOCK pChild = pb->pFirst; pChild != NULL; pChild = pChild->pNext)
      ProcessBlock(pdoc, pChild, ps);
   pb->nLastOrdinal = pdoc->cBlocks - 1;
}


///////////////////////////////////////////////////////////////////////////////


PMDDOC MdDoc_FromText(PCWSTR pch, int cch, PCWSTR pszBaseDir) {

   HANDLE hheap = HeapCreate(HEAP_NO_SERIALIZE | HEAP_GENERATE_EXCEPTIONS,
      64 * 1024, 0);
   if (hheap == NULL)
      return(NULL);

   PMDDOC pdoc = NULL;
   __try {
      pdoc = (PMDDOC) Md_Alloc(hheap, sizeof(MDDOC));
      pdoc->hheap = hheap;
      if (pszBaseDir != NULL)
         StringCchCopyW(pdoc->szBaseDir, chDIMOF(pdoc->szBaseDir), pszBaseDir);
      pdoc->pszSource = Md_StrDup(hheap, pch, cch);
      pdoc->cchSource = cch;
      pdoc->pRoot = Md_ParseBlocks(pdoc, pdoc->pszSource, cch);
      SLUGS slugs = { 0 };
      ProcessBlock(pdoc, pdoc->pRoot, &slugs);
   }
   __except (EXCEPTION_EXECUTE_HANDLER) {
      HeapDestroy(hheap);
      pdoc = NULL;
   }
   return(pdoc);
}


///////////////////////////////////////////////////////////////////////////////


PMDDOC MdDoc_FromBytes(const BYTE* pb, DWORD cb, PCWSTR pszBaseDir) {

   HANDLE hheap = HeapCreate(HEAP_NO_SERIALIZE | HEAP_GENERATE_EXCEPTIONS,
      0, 0);
   if (hheap == NULL)
      return(NULL);

   PMDDOC pdoc = NULL;
   __try {
      int cch = 0;
      PWSTR psz = Md_DecodeBytes(hheap, pb, cb, &cch);
      pdoc = MdDoc_FromText(psz, cch, pszBaseDir);
   }
   __except (EXCEPTION_EXECUTE_HANDLER) {
      pdoc = NULL;
   }
   HeapDestroy(hheap);
   return(pdoc);
}


///////////////////////////////////////////////////////////////////////////////


void MdDoc_Destroy(PMDDOC pdoc) {

   if (pdoc == NULL)
      return;
   for (int i = 0; i < pdoc->cImages; i++)
      Md_ImageRelease(&pdoc->pImages[i]);
   HeapDestroy(pdoc->hheap);
}


///////////////////////////////////////////////////////////////////////////////


static int FindHeading(PMDBLOCK pb, PCWSTR pszSlug) {

   if (pb->type == MDB_HEADING && pb->pszSlug != NULL &&
      lstrcmpiW(pb->pszSlug, pszSlug) == 0)
      return(pb->nOrdinal);
   for (PMDBLOCK pChild = pb->pFirst; pChild != NULL; pChild = pChild->pNext) {
      int n = FindHeading(pChild, pszSlug);
      if (n >= 0)
         return(n);
   }
   return(-1);
}


int MdDoc_FindHeading(PMDDOC pdoc, PCWSTR pszSlug) {

   if (pdoc == NULL || pdoc->pRoot == NULL)
      return(-1);
   return(FindHeading(pdoc->pRoot, pszSlug));
}


//////////////////////////////// End of File //////////////////////////////////
