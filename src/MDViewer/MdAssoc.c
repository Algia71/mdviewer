/******************************************************************************
Module:  MdAssoc.c
Notices: MD Viewer
Purpose: Per-user file association. Everything lives under
         HKCU\Software\Classes, so no elevation is ever needed. Windows 10 lets
         only the user pick the default program (Explorer "Open with" or
         Settings), so the welcome page explains how when we are not it.
******************************************************************************/


#include "MdAssoc.h"
#include <shlwapi.h>
#include <shlobj.h>
#include <strsafe.h>
#include "Settings.h"


///////////////////////////////////////////////////////////////////////////////


#define PROGID            L"MDViewer.Markdown"
#define CLASSES           L"Software\\Classes\\"
#define SETTINGS_PREV     REG_SETTINGS L"\\PreviousAssoc"

static const PCWSTR s_apszExt[] = {
   L".md", L".markdown", L".mdown", L".mkd", L".mkdn"
};


///////////////////////////////////////////////////////////////////////////////


static void ExePath(PWSTR psz, DWORD cch) {

   GetModuleFileNameW(NULL, psz, cch);
}


static void OpenCommand(PWSTR psz, DWORD cch) {

   WCHAR szExe[MAX_PATH];
   ExePath(szExe, chDIMOF(szExe));
   StringCchPrintfW(psz, cch, L"\"%s\" \"%%1\"", szExe);
}


static BOOL SetStr(PCWSTR pszSubKey, PCWSTR pszName, PCWSTR pszValue) {

   HKEY hkey;
   LONG l = RegCreateKeyExW(HKEY_CURRENT_USER, pszSubKey, 0, NULL, 0,
      KEY_SET_VALUE, NULL, &hkey, NULL);
   if (l == ERROR_SUCCESS) {
      l = RegSetValueExW(hkey, pszName, 0, REG_SZ, (const BYTE*) pszValue,
         (lstrlenW(pszValue) + 1) * sizeof(WCHAR));
      RegCloseKey(hkey);
   }
   return(l == ERROR_SUCCESS);
}


static BOOL SetNone(PCWSTR pszSubKey, PCWSTR pszName) {

   HKEY hkey;
   LONG l = RegCreateKeyExW(HKEY_CURRENT_USER, pszSubKey, 0, NULL, 0,
      KEY_SET_VALUE, NULL, &hkey, NULL);
   if (l == ERROR_SUCCESS) {
      l = RegSetValueExW(hkey, pszName, 0, REG_NONE, NULL, 0);
      RegCloseKey(hkey);
   }
   return(l == ERROR_SUCCESS);
}


static BOOL GetStr(PCWSTR pszSubKey, PCWSTR pszName, PWSTR psz, DWORD cch) {

   DWORD cb = cch * sizeof(WCHAR);
   psz[0] = 0;
   LONG l = RegGetValueW(HKEY_CURRENT_USER, pszSubKey, pszName, RRF_RT_REG_SZ,
      NULL, psz, &cb);
   return(l == ERROR_SUCCESS);
}


static void DeleteValue(PCWSTR pszSubKey, PCWSTR pszName) {

   HKEY hkey;
   if (RegOpenKeyExW(HKEY_CURRENT_USER, pszSubKey, 0, KEY_SET_VALUE, &hkey) ==
      ERROR_SUCCESS) {
      RegDeleteValueW(hkey, pszName);
      RegCloseKey(hkey);
   }
}


///////////////////////////////////////////////////////////////////////////////


BOOL MdAssoc_Register(void) {

#ifdef MDVIEWER_TEST
   return(TRUE);                       // the installed program keeps it
#else
   WCHAR szExe[MAX_PATH], szCmd[MAX_PATH + 16], szIcon[MAX_PATH + 8];
   WCHAR szKey[256], szPrev[256];
   BOOL fOk = TRUE;

   ExePath(szExe, chDIMOF(szExe));
   OpenCommand(szCmd, chDIMOF(szCmd));
   StringCchPrintfW(szIcon, chDIMOF(szIcon), L"%s,0", szExe);

   fOk &= SetStr(CLASSES PROGID, NULL, L"Markdown Document");
   fOk &= SetStr(CLASSES PROGID L"\\DefaultIcon", NULL, szIcon);
   fOk &= SetStr(CLASSES PROGID L"\\shell\\open\\command", NULL, szCmd);

   PCWSTR pszExeName = PathFindFileNameW(szExe);
   StringCchPrintfW(szKey, chDIMOF(szKey), CLASSES L"Applications\\%s",
      pszExeName);
   SetStr(szKey, L"FriendlyAppName", L"MD Viewer");
   StringCchPrintfW(szKey, chDIMOF(szKey),
      CLASSES L"Applications\\%s\\shell\\open\\command", pszExeName);
   SetStr(szKey, NULL, szCmd);

   for (int i = 0; i < chDIMOF(s_apszExt); i++) {
      PCWSTR pszExt = s_apszExt[i];
      StringCchPrintfW(szKey, chDIMOF(szKey), CLASSES L"%s", pszExt);

      // Remember a previous per-user default so /unregister can restore it
      if (GetStr(szKey, NULL, szPrev, chDIMOF(szPrev)) && szPrev[0] != 0 &&
         lstrcmpiW(szPrev, PROGID) != 0)
         SetStr(SETTINGS_PREV, pszExt, szPrev);

      fOk &= SetStr(szKey, NULL, PROGID);
      SetStr(szKey, L"Content Type", L"text/markdown");
      SetStr(szKey, L"PerceivedType", L"text");
      StringCchPrintfW(szKey, chDIMOF(szKey), CLASSES L"%s\\OpenWithProgids",
         pszExt);
      SetNone(szKey, PROGID);
      StringCchPrintfW(szKey, chDIMOF(szKey),
         CLASSES L"Applications\\%s\\SupportedTypes", pszExeName);
      SetStr(szKey, pszExt, L"");
   }

   SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
   return(fOk);
#endif
}


///////////////////////////////////////////////////////////////////////////////


BOOL MdAssoc_Unregister(void) {

#ifdef MDVIEWER_TEST
   return(TRUE);
#else
   WCHAR szExe[MAX_PATH], szKey[256], szCur[256], szPrev[256];

   ExePath(szExe, chDIMOF(szExe));
   for (int i = 0; i < chDIMOF(s_apszExt); i++) {
      PCWSTR pszExt = s_apszExt[i];
      StringCchPrintfW(szKey, chDIMOF(szKey), CLASSES L"%s", pszExt);
      if (GetStr(szKey, NULL, szCur, chDIMOF(szCur)) &&
         lstrcmpiW(szCur, PROGID) == 0) {
         if (GetStr(SETTINGS_PREV, pszExt, szPrev, chDIMOF(szPrev)) &&
            szPrev[0] != 0)
            SetStr(szKey, NULL, szPrev);
         else
            DeleteValue(szKey, NULL);
      }
      StringCchPrintfW(szKey, chDIMOF(szKey), CLASSES L"%s\\OpenWithProgids",
         pszExt);
      DeleteValue(szKey, PROGID);
   }

   SHDeleteKeyW(HKEY_CURRENT_USER, CLASSES PROGID);
   StringCchPrintfW(szKey, chDIMOF(szKey), CLASSES L"Applications\\%s",
      PathFindFileNameW(szExe));
   SHDeleteKeyW(HKEY_CURRENT_USER, szKey);
   SHDeleteKeyW(HKEY_CURRENT_USER, REG_SETTINGS);

   SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
   return(TRUE);
#endif
}


///////////////////////////////////////////////////////////////////////////////


BOOL MdAssoc_IsRegistered(void) {

   WCHAR sz[MAX_PATH + 16];
   return(GetStr(CLASSES PROGID L"\\shell\\open\\command", NULL, sz,
      chDIMOF(sz)));
}


BOOL MdAssoc_IsCurrent(void) {

   WCHAR sz[MAX_PATH + 16], szCmd[MAX_PATH + 16];
   OpenCommand(szCmd, chDIMOF(szCmd));
   return(GetStr(CLASSES PROGID L"\\shell\\open\\command", NULL, sz,
      chDIMOF(sz)) && lstrcmpiW(sz, szCmd) == 0);
}


BOOL MdAssoc_IsDefault(void) {

   WCHAR sz[MAX_PATH], szExe[MAX_PATH];
   DWORD cch = chDIMOF(sz);
   ExePath(szExe, chDIMOF(szExe));
   if (FAILED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, L".md",
      L"open", sz, &cch)))
      return(FALSE);
   return(lstrcmpiW(sz, szExe) == 0);
}


//////////////////////////////// End of File //////////////////////////////////
