/******************************************************************************
Module:  DarkMode.c
Notices: MD Viewer
Purpose: Dark title bars (documented DWM attribute), plus dark menus and
         dark standard controls through the uxtheme entry points that Windows
         exports by ordinal since Windows 10 1903 (build 18362): the same
         ones the Windows 10 accessories use. On older builds they are simply
         not used and menus and buttons stay light.
******************************************************************************/


#include "DarkMode.h"
#include <dwmapi.h>
#include <shlwapi.h>
#include <uxtheme.h>


///////////////////////////////////////////////////////////////////////////////


#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE   20
#endif

typedef enum {
   PAM_DEFAULT,
   PAM_ALLOWDARK,
   PAM_FORCEDARK,
   PAM_FORCELIGHT
} PREFERREDAPPMODE;

typedef PREFERREDAPPMODE (WINAPI* PFNSETPREFERREDAPPMODE)(PREFERREDAPPMODE);
typedef BOOL (WINAPI* PFNALLOWDARKMODEFORWINDOW)(HWND, BOOL);
typedef void (WINAPI* PFNFLUSHMENUTHEMES)(void);
typedef void (WINAPI* PFNREFRESHIMMERSIVECOLORPOLICYSTATE)(void);

static BOOL                      s_fInit;
static PFNREFRESHIMMERSIVECOLORPOLICYSTATE
                                 s_pfnRefreshImmersiveColorPolicyState; // 104
static PFNSETPREFERREDAPPMODE    s_pfnSetPreferredAppMode;     // ordinal 135
static PFNALLOWDARKMODEFORWINDOW s_pfnAllowDarkModeForWindow;  // ordinal 133
static PFNFLUSHMENUTHEMES        s_pfnFlushMenuThemes;         // ordinal 136


///////////////////////////////////////////////////////////////////////////////


static void DarkMode_Init(void) {

   if (s_fInit)
      return;
   s_fInit = TRUE;

   WCHAR szBuild[16];
   DWORD cb = sizeof(szBuild);
   if (RegGetValueW(HKEY_LOCAL_MACHINE,
      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber",
      RRF_RT_REG_SZ, NULL, szBuild, &cb) != ERROR_SUCCESS ||
      StrToIntW(szBuild) < 18362)
      return;

   HMODULE hmod = LoadLibraryExW(L"uxtheme.dll", NULL,
      LOAD_LIBRARY_SEARCH_SYSTEM32);
   if (hmod == NULL)
      return;
   s_pfnRefreshImmersiveColorPolicyState = (PFNREFRESHIMMERSIVECOLORPOLICYSTATE)
      GetProcAddress(hmod, MAKEINTRESOURCEA(104));
   s_pfnAllowDarkModeForWindow = (PFNALLOWDARKMODEFORWINDOW)
      GetProcAddress(hmod, MAKEINTRESOURCEA(133));
   s_pfnSetPreferredAppMode = (PFNSETPREFERREDAPPMODE)
      GetProcAddress(hmod, MAKEINTRESOURCEA(135));
   s_pfnFlushMenuThemes = (PFNFLUSHMENUTHEMES)
      GetProcAddress(hmod, MAKEINTRESOURCEA(136));
}


void DarkMode_SetApp(BOOL fDark) {

   DarkMode_Init();
   if (s_pfnSetPreferredAppMode != NULL)
      s_pfnSetPreferredAppMode(fDark ? PAM_FORCEDARK : PAM_FORCELIGHT);
   if (s_pfnRefreshImmersiveColorPolicyState != NULL)
      s_pfnRefreshImmersiveColorPolicyState();
   if (s_pfnFlushMenuThemes != NULL)
      s_pfnFlushMenuThemes();
}


void DarkMode_SetWindow(HWND hwnd, BOOL fDark) {

   DarkMode_Init();
   if (s_pfnAllowDarkModeForWindow != NULL)    // its system menu too
      s_pfnAllowDarkModeForWindow(hwnd, fDark);
   DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &fDark,
      sizeof(fDark));
}


void DarkMode_SetControl(HWND hwndCtl, BOOL fDark) {

   DarkMode_Init();
   if (s_pfnAllowDarkModeForWindow != NULL)
      s_pfnAllowDarkModeForWindow(hwndCtl, fDark);
   SetWindowTheme(hwndCtl, fDark ? L"DarkMode_Explorer" : NULL, NULL);
}


//////////////////////////////// End of File //////////////////////////////////
