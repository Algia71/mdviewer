/******************************************************************************
Module:  Settings.c
Notices: MD Viewer
Purpose: Per-user settings and recently opened files (see Settings.h).
******************************************************************************/


#include "Settings.h"
#include <shlwapi.h>
#include <strsafe.h>


///////////////////////////////////////////////////////////////////////////////


#define MAX_RECENT        10          // recently opened files


BOOL IsItalian(void) {

   return(PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ITALIAN);
}


DWORD Settings_GetDword(PCWSTR pszName, DWORD dwDefault) {

   DWORD dw = 0, cb = sizeof(dw);
   if (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, pszName, RRF_RT_REG_DWORD,
      NULL, &dw, &cb) != ERROR_SUCCESS)
      dw = dwDefault;
   return(dw);
}


void Settings_SetDword(PCWSTR pszName, DWORD dw) {

   RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, pszName, REG_DWORD, &dw,
      sizeof(dw));
}


///////////////////////////////////////////////////////////////////////////////
// Recently opened files: full paths, the most recent first, in the
// REG_MULTI_SZ value "Recent". Every change rereads the value, so that
// programs open at the same time all add to one list.


typedef struct {
   int   c;
   WCHAR asz[MAX_RECENT][MAX_PATH];
} RECENT, *PRECENT;


static void Recent_Read(PRECENT pr) {

   WCHAR sz[MAX_RECENT * MAX_PATH + 2];
   DWORD cb = sizeof(sz) - 2 * sizeof(WCHAR);
   pr->c = 0;
   ZeroMemory(sz, sizeof(sz));
   if (RegGetValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Recent",
      RRF_RT_REG_MULTI_SZ, NULL, sz, &cb) != ERROR_SUCCESS)
      return;
   for (PCWSTR p = sz; *p != 0 && pr->c < MAX_RECENT; p += lstrlenW(p) + 1)
      StringCchCopyW(pr->asz[pr->c++], MAX_PATH, p);
}


static void Recent_Write(const RECENT* pr) {

   WCHAR sz[MAX_RECENT * MAX_PATH + 2];
   int cch = 0;
   for (int i = 0; i < pr->c; i++) {
      StringCchCopyW(sz + cch, chDIMOF(sz) - cch, pr->asz[i]);
      cch += lstrlenW(pr->asz[i]) + 1;
   }
   sz[cch++] = 0;
   RegSetKeyValueW(HKEY_CURRENT_USER, REG_SETTINGS, L"Recent", REG_MULTI_SZ,
      sz, cch * sizeof(WCHAR));
}


static int Recent_Find(const RECENT* pr, PCWSTR pszPath) {

   for (int i = 0; i < pr->c; i++) {
      if (lstrcmpiW(pr->asz[i], pszPath) == 0)
         return(i);
   }
   return(-1);
}


// Puts a file at the top of the list
void Recent_Add(PCWSTR pszPath) {

   RECENT r;
   Recent_Read(&r);
   int i = Recent_Find(&r, pszPath);
   if (i == 0 && lstrcmpW(r.asz[0], pszPath) == 0)
      return;                          // already there
   if (i < 0)
      i = chMIN(r.c, MAX_RECENT - 1);
   else
      r.c--;
   MoveMemory(r.asz[1], r.asz[0], i * sizeof(r.asz[0]));
   StringCchCopyW(r.asz[0], MAX_PATH, pszPath);
   r.c = chMIN(r.c + 1, MAX_RECENT);
   Recent_Write(&r);
}


void Recent_Remove(PCWSTR pszPath) {

   RECENT r;
   Recent_Read(&r);
   int i = Recent_Find(&r, pszPath);
   if (i < 0)
      return;
   r.c--;
   MoveMemory(r.asz[i], r.asz[i + 1], (r.c - i) * sizeof(r.asz[0]));
   Recent_Write(&r);
}


static void AppendEscaped(PWSTR psz, int cchMax, int* pcch, PCWSTR pszAdd,
   BOOL fEscape) {

   for (; *pszAdd != 0 && *pcch + 3 < cchMax; pszAdd++) {
      WCHAR c = *pszAdd;
      if (fEscape && ((c >= 0x21 && c <= 0x2F) || (c >= 0x3A && c <= 0x40) ||
         (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E)))
         psz[(*pcch)++] = L'\\';       // Markdown takes it literally
      psz[(*pcch)++] = c;
   }
   psz[*pcch] = 0;
}


// The "Recent files" section of the welcome page (process heap), or NULL
// when the list is empty. Each file links to its full path, which
// the view recognizes on the welcome page.
PWSTR Recent_Markdown(void) {

   RECENT r;
   Recent_Read(&r);
   if (r.c == 0)
      return(NULL);
   int cchMax = r.c * (6 * MAX_PATH + 32) + 256, cch = 0;
   PWSTR psz = (PWSTR) HeapAlloc(GetProcessHeap(), 0, cchMax * sizeof(WCHAR));
   if (psz == NULL)
      return(NULL);
   psz[0] = 0;
   AppendEscaped(psz, cchMax, &cch, L"## Recent files\n\n", FALSE);
   for (int i = 0; i < r.c; i++) {
      WCHAR szDir[MAX_PATH];
      StringCchCopyW(szDir, chDIMOF(szDir), r.asz[i]);
      PathRemoveFileSpecW(szDir);
      AppendEscaped(psz, cchMax, &cch, L"- [", FALSE);
      AppendEscaped(psz, cchMax, &cch, PathFindFileNameW(r.asz[i]), TRUE);
      AppendEscaped(psz, cchMax, &cch, L"](<", FALSE);
      AppendEscaped(psz, cchMax, &cch, r.asz[i], TRUE);
      AppendEscaped(psz, cchMax, &cch, L">) \x2014 ", FALSE);
      AppendEscaped(psz, cchMax, &cch, szDir, TRUE);
      AppendEscaped(psz, cchMax, &cch, L"\n", FALSE);
   }
   AppendEscaped(psz, cchMax, &cch,
      L"\nCtrl+click a file to open it in a new tab, Shift+click in a new "
      L"window.\n", FALSE);
   return(psz);
}


//////////////////////////////// End of File //////////////////////////////////
