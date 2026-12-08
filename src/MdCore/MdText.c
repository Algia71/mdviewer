/******************************************************************************
Module:  MdText.c
Notices: MD Viewer
Purpose: Memory, string, character and encoding helpers.
******************************************************************************/


#include "MdInt.h"


///////////////////////////////////////////////////////////////////////////////


PVOID Md_Alloc(HANDLE hheap, SIZE_T cb) {

   return(HeapAlloc(hheap, HEAP_ZERO_MEMORY | HEAP_GENERATE_EXCEPTIONS,
      (cb == 0) ? 1 : cb));
}


///////////////////////////////////////////////////////////////////////////////


PVOID Md_ReAlloc(HANDLE hheap, PVOID pv, SIZE_T cb) {

   if (pv == NULL)
      return(Md_Alloc(hheap, cb));
   return(HeapReAlloc(hheap, HEAP_ZERO_MEMORY | HEAP_GENERATE_EXCEPTIONS,
      pv, (cb == 0) ? 1 : cb));
}


///////////////////////////////////////////////////////////////////////////////


void Md_Free(HANDLE hheap, PVOID pv) {

   if (pv != NULL)
      HeapFree(hheap, 0, pv);
}


///////////////////////////////////////////////////////////////////////////////


static ULONG HashStr(PCWSTR psz) {

   ULONG h = 2166136261u;           // FNV-1a
   for (; *psz != 0; psz++)
      h = (h ^ *psz) * 16777619u;
   return(h);
}


int* Md_HashFind(const MDSTRHASH* ph, PCWSTR psz) {

   if (ph->cSlots == 0)
      return(NULL);
   int iMask = ph->cSlots - 1;
   for (int i = (int) (HashStr(psz) & iMask); ph->pSlots[i].psz != NULL;
      i = (i + 1) & iMask) {
      if (CompareStringOrdinal(ph->pSlots[i].psz, -1, psz, -1, FALSE) ==
         CSTR_EQUAL)
         return(&ph->pSlots[i].iValue);
   }
   return(NULL);
}


void Md_HashAdd(HANDLE hheap, PMDSTRHASH ph, PCWSTR psz, int iValue) {

   if ((ph->c + 1) * 2 > ph->cSlots) {    // keep at most half full
      int cNew = chMAX(ph->cSlots * 2, 64);
      PMDHASHSLOT pNew = (PMDHASHSLOT) Md_Alloc(hheap,
         (SIZE_T) cNew * sizeof(MDHASHSLOT));
      for (int j = 0; j < ph->cSlots; j++) {
         if (ph->pSlots[j].psz == NULL)
            continue;
         int i = (int) (HashStr(ph->pSlots[j].psz) & (cNew - 1));
         while (pNew[i].psz != NULL)
            i = (i + 1) & (cNew - 1);
         pNew[i] = ph->pSlots[j];
      }
      Md_Free(hheap, ph->pSlots);
      ph->pSlots = pNew;
      ph->cSlots = cNew;
   }
   int iMask = ph->cSlots - 1;
   int i = (int) (HashStr(psz) & iMask);
   while (ph->pSlots[i].psz != NULL)
      i = (i + 1) & iMask;
   ph->pSlots[i].psz = psz;
   ph->pSlots[i].iValue = iValue;
   ph->c++;
}


///////////////////////////////////////////////////////////////////////////////


void Md_Grow(HANDLE hheap, PVOID* ppv, int* pcMax, int cNeeded,
   SIZE_T cbElem) {

   if (cNeeded > *pcMax) {
      int cNew = chMAX(cNeeded, *pcMax * 2);
      cNew = chMAX(cNew, 16);
      *ppv = Md_ReAlloc(hheap, *ppv, (SIZE_T) cNew * cbElem);
      *pcMax = cNew;
   }
}


///////////////////////////////////////////////////////////////////////////////


PWSTR Md_StrDup(HANDLE hheap, PCWSTR pch, int cch) {

   PWSTR psz = (PWSTR) Md_Alloc(hheap, ((SIZE_T) cch + 1) * sizeof(WCHAR));
   if (cch > 0)
      CopyMemory(psz, pch, cch * sizeof(WCHAR));
   psz[cch] = 0;
   return(psz);
}


///////////////////////////////////////////////////////////////////////////////


void MdStr_Init(MDSTR* ps, HANDLE hheap) {

   ZeroMemory(ps, sizeof(*ps));
   ps->hheap = hheap;
}


void MdStr_Append(MDSTR* ps, PCWSTR pch, int cch) {

   if (cch <= 0)
      return;
   if (ps->cch + cch + 1 > ps->cchMax) {
      int cchNew = chMAX(ps->cchMax * 2, ps->cch + cch + 1);
      cchNew = chMAX(cchNew, 64);
      ps->p = (PWSTR) Md_ReAlloc(ps->hheap, ps->p, cchNew * sizeof(WCHAR));
      ps->cchMax = cchNew;
   }
   CopyMemory(ps->p + ps->cch, pch, cch * sizeof(WCHAR));
   ps->cch += cch;
   ps->p[ps->cch] = 0;
}


void MdStr_AppendCh(MDSTR* ps, WCHAR ch) {

   MdStr_Append(ps, &ch, 1);
}


void MdStr_Free(MDSTR* ps) {

   Md_Free(ps->hheap, ps->p);
   ps->p = NULL;
   ps->cch = ps->cchMax = 0;
}


///////////////////////////////////////////////////////////////////////////////


BOOL Md_IsAsciiPunct(WCHAR ch) {

   return(chINRANGE(33, ch, 47) || chINRANGE(58, ch, 64) ||
      chINRANGE(91, ch, 96) || chINRANGE(123, ch, 126));
}


BOOL Md_IsPunct(WCHAR ch) {

   WORD wType = 0;
   if (ch < 128)
      return(Md_IsAsciiPunct(ch));
   GetStringTypeW(CT_CTYPE1, &ch, 1, &wType);
   return((wType & C1_PUNCT) != 0);
}


BOOL Md_IsUnicodeWs(WCHAR ch) {

   return(ch == L' ' || ch == L'\t' || ch == L'\n' || ch == L'\r' ||
      ch == L'\f' || ch == 0x00A0 || ch == 0x1680 ||
      chINRANGE(0x2000, ch, 0x200A) || ch == 0x202F || ch == 0x205F ||
      ch == 0x3000);
}


BOOL Md_IsAsciiAlpha(WCHAR ch) {

   return(chINRANGE(L'a', ch, L'z') || chINRANGE(L'A', ch, L'Z'));
}


BOOL Md_IsAsciiAlnum(WCHAR ch) {

   return(Md_IsAsciiAlpha(ch) || chINRANGE(L'0', ch, L'9'));
}


BOOL Md_InSet(WCHAR ch, PCWSTR pszSet) {

   if (ch == 0)
      return(FALSE);
   for (; *pszSet != 0; pszSet++) {
      if (*pszSet == ch)
         return(TRUE);
   }
   return(FALSE);
}


BOOL Md_StartsWithI(PCWSTR pch, int cch, PCWSTR pszPrefix) {

   int n = lstrlenW(pszPrefix);
   if (n > cch)
      return(FALSE);
   return(CompareStringOrdinal(pch, n, pszPrefix, n, TRUE) == CSTR_EQUAL);
}


BOOL Md_IsBlank(PCWSTR pch, int cch) {

   for (int i = 0; i < cch; i++) {
      if (pch[i] != L' ' && pch[i] != L'\t' && pch[i] != L'\n' &&
         pch[i] != L'\r')
         return(FALSE);
   }
   return(TRUE);
}


///////////////////////////////////////////////////////////////////////////////


static const struct {
   PCWSTR pszName;
   WCHAR  ch;
} s_aEntities[] = {
   { L"amp",    L'&'   }, { L"lt",     L'<'   }, { L"gt",     L'>'   },
   { L"quot",   L'"'   }, { L"apos",   L'\''  }, { L"nbsp",   0x00A0 },
   { L"copy",   0x00A9 }, { L"reg",    0x00AE }, { L"trade",  0x2122 },
   { L"hellip", 0x2026 }, { L"mdash",  0x2014 }, { L"ndash",  0x2013 },
   { L"lsquo",  0x2018 }, { L"rsquo",  0x2019 }, { L"ldquo",  0x201C },
   { L"rdquo",  0x201D }, { L"laquo",  0x00AB }, { L"raquo",  0x00BB },
   { L"bull",   0x2022 }, { L"middot", 0x00B7 }, { L"deg",    0x00B0 },
   { L"plusmn", 0x00B1 }, { L"times",  0x00D7 }, { L"divide", 0x00F7 },
   { L"micro",  0x00B5 }, { L"para",   0x00B6 }, { L"sect",   0x00A7 },
   { L"euro",   0x20AC }, { L"pound",  0x00A3 }, { L"yen",    0x00A5 },
   { L"cent",   0x00A2 }, { L"larr",   0x2190 }, { L"uarr",   0x2191 },
   { L"rarr",   0x2192 }, { L"darr",   0x2193 }, { L"harr",   0x2194 },
   { L"lArr",   0x21D0 }, { L"rArr",   0x21D2 }, { L"hArr",   0x21D4 },
   { L"le",     0x2264 }, { L"ge",     0x2265 }, { L"ne",     0x2260 },
   { L"asymp",  0x2248 }, { L"infin",  0x221E }, { L"minus",  0x2212 },
   { L"sum",    0x2211 }, { L"prod",   0x220F }, { L"radic",  0x221A },
   { L"frac12", 0x00BD }, { L"frac14", 0x00BC }, { L"frac34", 0x00BE },
   { L"sup1",   0x00B9 }, { L"sup2",   0x00B2 }, { L"sup3",   0x00B3 },
   { L"iexcl",  0x00A1 }, { L"iquest", 0x00BF }, { L"shy",    0x00AD },
   { L"ensp",   0x2002 }, { L"emsp",   0x2003 }, { L"thinsp", 0x2009 },
   { L"zwnj",   0x200C }, { L"zwj",    0x200D }, { L"dagger", 0x2020 },
   { L"Dagger", 0x2021 }, { L"permil", 0x2030 }, { L"prime",  0x2032 },
   { L"alpha",  0x03B1 }, { L"beta",   0x03B2 }, { L"gamma",  0x03B3 },
   { L"delta",  0x03B4 }, { L"epsilon",0x03B5 }, { L"theta",  0x03B8 },
   { L"lambda", 0x03BB }, { L"mu",     0x03BC }, { L"pi",     0x03C0 },
   { L"sigma",  0x03C3 }, { L"tau",    0x03C4 }, { L"phi",    0x03C6 },
   { L"omega",  0x03C9 }, { L"Delta",  0x0394 }, { L"Sigma",  0x03A3 },
   { L"Omega",  0x03A9 }, { L"agrave", 0x00E0 }, { L"aacute", 0x00E1 },
   { L"egrave", 0x00E8 }, { L"eacute", 0x00E9 }, { L"igrave", 0x00EC },
   { L"iacute", 0x00ED }, { L"ograve", 0x00F2 }, { L"oacute", 0x00F3 },
   { L"ugrave", 0x00F9 }, { L"uacute", 0x00FA }, { L"Agrave", 0x00C0 },
   { L"Egrave", 0x00C8 }, { L"Eacute", 0x00C9 }, { L"ccedil", 0x00E7 },
   { L"ntilde", 0x00F1 }, { L"auml",   0x00E4 }, { L"ouml",   0x00F6 },
   { L"uuml",   0x00FC }, { L"Auml",   0x00C4 }, { L"Ouml",   0x00D6 },
   { L"Uuml",   0x00DC }, { L"szlig",  0x00DF }, { L"check",  0x2713 },
   { L"cross",  0x2717 }, { L"star",   0x2606 }, { L"starf",  0x2605 },
   { L"hearts", 0x2665 }, { L"spades", 0x2660 }, { L"clubs",  0x2663 },
   { L"diams",  0x2666 }, { L"loz",    0x25CA }, { L"emsp13", 0x2004 }
};


// Decodes an entity starting at pch[0] == '&'. Returns the number of source
// characters consumed (0 if this is not a valid entity).
int Md_DecodeEntity(PCWSTR pch, int cch, PWSTR pszOut, int* pcchOut) {

   if (cch < 3 || pch[0] != L'&')
      return(0);

   if (pch[1] == L'#') {
      int i = 2, nDigits = 0;
      DWORD dw = 0;
      if (i < cch && (pch[i] == L'x' || pch[i] == L'X')) {
         for (i++; i < cch && nDigits < 7; i++, nDigits++) {
            WCHAR c = pch[i];
            if (chINRANGE(L'0', c, L'9'))      dw = dw * 16 + (c - L'0');
            else if (chINRANGE(L'a', c, L'f')) dw = dw * 16 + (c - L'a' + 10);
            else if (chINRANGE(L'A', c, L'F')) dw = dw * 16 + (c - L'A' + 10);
            else break;
         }
      } else {
         for (; i < cch && nDigits < 8 && chINRANGE(L'0', pch[i], L'9');
            i++, nDigits++)
            dw = dw * 10 + (pch[i] - L'0');
      }
      if (nDigits == 0 || i >= cch || pch[i] != L';')
         return(0);
      if (dw == 0 || dw > 0x10FFFF || chINRANGE(0xD800, dw, 0xDFFF))
         dw = 0xFFFD;
      if (dw >= 0x10000) {
         dw -= 0x10000;
         pszOut[0] = (WCHAR) (0xD800 + (dw >> 10));
         pszOut[1] = (WCHAR) (0xDC00 + (dw & 0x3FF));
         *pcchOut = 2;
      } else {
         pszOut[0] = (WCHAR) dw;
         *pcchOut = 1;
      }
      return(i + 1);
   }

   int i = 1;
   while (i < cch && i < 34 && Md_IsAsciiAlnum(pch[i]))
      i++;
   if (i == 1 || i >= cch || pch[i] != L';')
      return(0);
   int cchName = i - 1;
   for (int e = 0; e < chDIMOF(s_aEntities); e++) {
      if (lstrlenW(s_aEntities[e].pszName) == cchName &&
         wcsncmp(s_aEntities[e].pszName, pch + 1, cchName) == 0) {
         pszOut[0] = s_aEntities[e].ch;
         *pcchOut = 1;
         return(i + 1);
      }
   }
   return(0);
}


///////////////////////////////////////////////////////////////////////////////


// Appends text resolving backslash escapes and entities (link destinations)
void Md_AppendUnescaped(MDSTR* ps, PCWSTR pch, int cch) {

   for (int i = 0; i < cch; ) {
      if (pch[i] == L'\\' && i + 1 < cch && Md_IsAsciiPunct(pch[i + 1])) {
         MdStr_AppendCh(ps, pch[i + 1]);
         i += 2;
      } else if (pch[i] == L'&') {
         WCHAR sz[2];
         int cchOut = 0;
         int n = Md_DecodeEntity(pch + i, cch - i, sz, &cchOut);
         if (n > 0) {
            MdStr_Append(ps, sz, cchOut);
            i += n;
         } else {
            MdStr_AppendCh(ps, pch[i++]);
         }
      } else {
         MdStr_AppendCh(ps, pch[i++]);
      }
   }
}


///////////////////////////////////////////////////////////////////////////////


// Converts raw file bytes to UTF-16 (BOM detection, UTF-8, ANSI fallback)
PWSTR Md_DecodeBytes(HANDLE hheap, const BYTE* pb, DWORD cb, int* pcch) {

   PWSTR psz = NULL;
   int cch = 0;

   if (cb >= 2 && pb[0] == 0xFF && pb[1] == 0xFE) {
      cch = (int) ((cb - 2) / 2);
      psz = (PWSTR) Md_Alloc(hheap, ((SIZE_T) cch + 1) * sizeof(WCHAR));
      CopyMemory(psz, pb + 2, cch * sizeof(WCHAR));
   } else if (cb >= 2 && pb[0] == 0xFE && pb[1] == 0xFF) {
      cch = (int) ((cb - 2) / 2);
      psz = (PWSTR) Md_Alloc(hheap, ((SIZE_T) cch + 1) * sizeof(WCHAR));
      for (int i = 0; i < cch; i++)
         psz[i] = (WCHAR) ((pb[2 + i * 2] << 8) | pb[3 + i * 2]);
   } else {
      UINT uCodePage = CP_UTF8;
      if (cb >= 3 && pb[0] == 0xEF && pb[1] == 0xBB && pb[2] == 0xBF) {
         pb += 3;
         cb -= 3;
      }
      cch = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (PCSTR) pb,
         (int) cb, NULL, 0);
      if (cch == 0 && cb > 0) {
         uCodePage = CP_ACP;
         cch = MultiByteToWideChar(CP_ACP, 0, (PCSTR) pb, (int) cb, NULL, 0);
      }
      psz = (PWSTR) Md_Alloc(hheap, ((SIZE_T) cch + 1) * sizeof(WCHAR));
      if (cch > 0)
         MultiByteToWideChar(uCodePage, 0, (PCSTR) pb, (int) cb, psz, cch);
   }
   psz[cch] = 0;
   *pcch = cch;
   return(psz);
}


///////////////////////////////////////////////////////////////////////////////


static int SkipWsNl(PCWSTR p, int n, int i) {

   while (i < n && (p[i] == L' ' || p[i] == L'\n' || p[i] == L'\t'))
      i++;
   return(i);
}


static int FindSeq(PCWSTR p, int n, int i, PCWSTR pszSeq) {

   int cchSeq = lstrlenW(pszSeq);
   for (; i + cchSeq <= n; i++) {
      if (wcsncmp(p + i, pszSeq, cchSeq) == 0)
         return(i + cchSeq);
   }
   return(0);
}


// Scans an inline HTML tag (CommonMark "raw HTML"). Returns its length or 0.
int Md_ScanHtmlTag(PCWSTR p, int n, HTMLTAG* ptag) {

   ZeroMemory(ptag, sizeof(*ptag));
   if (n < 3 || p[0] != L'<')
      return(0);

   if (p[1] == L'!') {
      if (n >= 4 && p[2] == L'-' && p[3] == L'-') {
         ptag->nKind = HTK_COMMENT;
         return(FindSeq(p, n, 2, L"-->"));
      }
      if (Md_StartsWithI(p, n, L"<![CDATA[")) {
         ptag->nKind = HTK_OTHER;
         return(FindSeq(p, n, 9, L"]]>"));
      }
      if (Md_IsAsciiAlpha(p[2])) {
         ptag->nKind = HTK_OTHER;
         return(FindSeq(p, n, 2, L">"));
      }
      return(0);
   }
   if (p[1] == L'?') {
      ptag->nKind = HTK_OTHER;
      return(FindSeq(p, n, 2, L"?>"));
   }

   int j = 1;
   BOOL fClose = FALSE;
   if (p[j] == L'/') {
      fClose = TRUE;
      j++;
   }
   if (j >= n || !Md_IsAsciiAlpha(p[j]))
      return(0);
   int iName = j;
   while (j < n && (Md_IsAsciiAlnum(p[j]) || p[j] == L'-'))
      j++;
   ptag->pchName = p + iName;
   ptag->cchName = j - iName;

   if (fClose) {
      j = SkipWsNl(p, n, j);
      if (j < n && p[j] == L'>') {
         ptag->nKind = HTK_CLOSE;
         return(j + 1);
      }
      return(0);
   }

   for (;;) {
      int k = SkipWsNl(p, n, j);
      if (k >= n)
         return(0);
      if (p[k] == L'>') {
         ptag->nKind = HTK_OPEN;
         return(k + 1);
      }
      if (p[k] == L'/' && k + 1 < n && p[k + 1] == L'>') {
         ptag->nKind = HTK_OPEN;
         return(k + 2);
      }
      if (k == j)
         return(0);     // attributes must be separated by whitespace
      if (!(Md_IsAsciiAlpha(p[k]) || p[k] == L'_' || p[k] == L':'))
         return(0);
      for (k++; k < n && (Md_IsAsciiAlnum(p[k]) || Md_InSet(p[k], L"_.:-")); )
         k++;
      j = k;
      int m = SkipWsNl(p, n, k);
      if (m < n && p[m] == L'=') {
         m = SkipWsNl(p, n, m + 1);
         if (m >= n)
            return(0);
         if (p[m] == L'"' || p[m] == L'\'') {
            WCHAR q = p[m++];
            while (m < n && p[m] != q)
               m++;
            if (m >= n)
               return(0);
            m++;
         } else {
            int m0 = m;
            while (m < n && p[m] > L' ' && !Md_InSet(p[m], L"\"'=<>`"))
               m++;
            if (m == m0)
               return(0);
         }
         j = m;
      }
   }
}


BOOL Md_TagIs(const HTMLTAG* ptag, PCWSTR pszName) {

   int n = lstrlenW(pszName);
   return(ptag->cchName == n &&
      CompareStringOrdinal(ptag->pchName, n, pszName, n, TRUE) == CSTR_EQUAL);
}


// Returns the decoded value of an attribute of a scanned open tag, or NULL
PWSTR Md_HtmlAttr(HANDLE hheap, PCWSTR p, int n, PCWSTR pszName) {

   int cchName = lstrlenW(pszName);
   int j = 1;
   while (j < n && (Md_IsAsciiAlnum(p[j]) || p[j] == L'-'))
      j++;
   for (;;) {
      int k = SkipWsNl(p, n, j);
      if (k >= n || p[k] == L'>' || p[k] == L'/')
         return(NULL);
      int iAttr = k;
      while (k < n && (Md_IsAsciiAlnum(p[k]) || Md_InSet(p[k], L"_.:-")))
         k++;
      int cchAttr = k - iAttr;
      if (cchAttr == 0)
         return(NULL);
      int m = SkipWsNl(p, n, k);
      int iVal = -1, cchVal = 0;
      j = k;
      if (m < n && p[m] == L'=') {
         m = SkipWsNl(p, n, m + 1);
         if (m < n && (p[m] == L'"' || p[m] == L'\'')) {
            WCHAR q = p[m++];
            iVal = m;
            while (m < n && p[m] != q)
               m++;
            cchVal = m - iVal;
            m++;
         } else {
            iVal = m;
            while (m < n && p[m] > L' ' && !Md_InSet(p[m], L"\"'=<>`"))
               m++;
            cchVal = m - iVal;
         }
         j = m;
      }
      if (cchAttr == cchName && CompareStringOrdinal(p + iAttr, cchAttr,
         pszName, cchName, TRUE) == CSTR_EQUAL) {
         MDSTR s;
         MdStr_Init(&s, hheap);
         if (iVal >= 0)
            Md_AppendUnescaped(&s, p + iVal, cchVal);
         return(s.p ? s.p : Md_StrDup(hheap, L"", 0));
      }
   }
}


//////////////////////////////// End of File //////////////////////////////////
