/******************************************************************************
Module:  MdDump.c
Notices: MD Viewer
Purpose: Test tool: parses a Markdown file with MdCore and prints the block
         tree with its inline runs (UTF-8 on stdout).
******************************************************************************/


#include "..\src\MdCore\MdCore.h"
#include <stdio.h>


///////////////////////////////////////////////////////////////////////////////


static const char* s_apszType[] = {
   "DOCUMENT", "QUOTE", "LIST", "ITEM", "PARAGRAPH", "HEADING", "CODE",
   "HTML", "HR", "TABLE", "ROW", "CELL"
};


static void Print(PCWSTR pch, int cch) {

   char sz[4096];
   int cb = WideCharToMultiByte(CP_UTF8, 0, pch, chMIN(cch, 1000), sz,
      sizeof(sz) - 1, NULL, NULL);
   sz[cb] = 0;
   for (char* p = sz; *p; p++) {
      if (*p == '\n') *p = '|';
   }
   printf("%s", sz);
}


static void Dump(PMDDOC pdoc, PMDBLOCK pb, int nDepth) {

   printf("%*s%s #%d lines %d-%d", nDepth * 2, "", s_apszType[pb->type],
      pb->nOrdinal, pb->nStartLine, pb->nEndLine);
   if (pb->type == MDB_HEADING) printf(" h%d slug=", pb->nLevel);
   if (pb->pszSlug) Print(pb->pszSlug, lstrlenW(pb->pszSlug));
   if (pb->type == MDB_LIST) printf(" ordered=%d tight=%d start=%d",
      pb->fOrdered, pb->fTight, pb->nStart);
   if (pb->type == MDB_ITEM) printf(" task=%d", pb->nTask);
   if (pb->fHidden) printf(" hidden");
   printf("\n");
   if (pb->type == MDB_CODE) {
      printf("%*s  code: [", nDepth * 2, "");
      Print(pb->pszText, pb->cchText);
      printf("]\n");
   }
   for (int r = 0; r < pb->cRuns; r++) {
      PMDRUN pr = &pb->pRuns[r];
      printf("%*s  run %d type=%d flags=%d link=%d: [", nDepth * 2, "", r,
         pr->bType, pr->wFlags, pr->iLink);
      Print(pr->pch, pr->cch);
      printf("]");
      if (pr->iLink >= 0) {
         printf(" -> ");
         PCWSTR psz = MdDoc_LinkUrl(pdoc, pr->iLink);
         if (psz) Print(psz, lstrlenW(psz));
      }
      printf("\n");
   }
   for (PMDBLOCK p = pb->pFirst; p; p = p->pNext)
      Dump(pdoc, p, nDepth + 1);
}


int wmain(int argc, PWSTR argv[]) {

   if (argc < 2) {
      printf("usage: MdDump file.md\n");
      return(1);
   }
   HANDLE h = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, NULL,
      OPEN_EXISTING, 0, NULL);
   if (h == INVALID_HANDLE_VALUE) {
      printf("cannot open\n");
      return(1);
   }
   DWORD cb = GetFileSize(h, NULL), cbRead = 0;
   BYTE* pb = (BYTE*) HeapAlloc(GetProcessHeap(), 0, cb + 1);
   ReadFile(h, pb, cb, &cbRead, NULL);
   CloseHandle(h);
   PMDDOC pdoc = MdDoc_FromBytes(pb, cbRead, L".");
   if (pdoc == NULL) {
      printf("parse failed\n");
      return(1);
   }
   if (argc > 2 && (lstrcmpW(argv[2], L"-c") == 0 ||
      lstrcmpW(argv[2], L"-m") == 0)) {
      MDPOS s, e;
      MdDoc_AllRange(pdoc, &s, &e);
      if (argc > 4) {      // -c first-ordinal last-ordinal
         s.nOrdinal = _wtoi(argv[3]);
         e.nOrdinal = _wtoi(argv[4]);
      }
      printf("export: %d\n", MdExport_ToClipboard(NULL, pdoc, &s, &e,
         argv[2][1] == L'm'));
   } else if (argc > 2) {
      MDCONTEXT ctx;
      MDLAYOUT lay = { 0 };
      MdCtx_Init(&ctx);
      MdLayout_Build(&lay, pdoc, &ctx, _wtoi(argv[2]), 0, _wtoi(argv[2]));
      for (int i = 0; i < lay.cItems; i++) {
         PMDITEM pi = &lay.pItems[i];
         printf("%d type=%d x=%d y=%d cx=%d cy=%d ord=%d run=%d ich=%d [", i,
            pi->bType, pi->x, pi->y, pi->cx, pi->cy, pi->nOrdinal, pi->iRun,
            pi->ich);
         if (pi->bType == MDI_TEXT) Print(pi->pch, pi->cch);
         printf("]\n");
      }
   } else {
      Dump(pdoc, pdoc->pRoot, 0);
   }
   MdDoc_Destroy(pdoc);
   return(0);
}


//////////////////////////////// End of File //////////////////////////////////
