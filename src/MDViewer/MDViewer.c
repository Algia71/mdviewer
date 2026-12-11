/******************************************************************************
Module:  MDViewer.c
Notices: MD Viewer
Purpose: Program start. One process shows all the windows, so that a tab can
         move from one to another: when MD Viewer is already running, a new
         process only tells it what to open and ends.

         MDViewer.exe [file...]       opens the files, or a new window; the
                                      first one also reopens the windows
                                      open when it last ended
         MDViewer.exe /register       file association (see MdAssoc.h)
         MDViewer.exe /unregister
         MDViewer.exe /separate ...   in a process of its own (load test)
******************************************************************************/


#include "..\CmnHdr.h"
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <strsafe.h>
#include "Frame.h"
#include "MdAssoc.h"
#include "Settings.h"


///////////////////////////////////////////////////////////////////////////////


#define WNDCLASS_SERVER  APP_ID L".Server"      // message-only window
#define MUTEX_INSTANCE   L"Local\\" APP_ID L".Instance"

#define COPYDATA_OPEN    0x3256444D             // 'MDV2'
#define WM_APP_OPEN      (WM_APP + 1)           // lParam: files (process heap)

#define WAIT_SERVER      5000                   // ms, for it to start or end
#define WAIT_ANSWER      20000                  // ms, if it is busy


///////////////////////////////////////////////////////////////////////////////
// The running instance


// A list of files as Frame_OpenFiles takes it
static BOOL IsFileList(PCWSTR psz, DWORD cb) {

   DWORD cch = cb / sizeof(WCHAR);
   if (psz == NULL || cb % sizeof(WCHAR) != 0 || cch < 1 || cch > 0x100000 ||
      psz[cch - 1] != 0 || (cch > 1 && psz[cch - 2] != 0))
      return(FALSE);
   return(TRUE);
}


static LRESULT WINAPI Server_WndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
   LPARAM lParam) {

   switch (uMsg) {
   case WM_COPYDATA: {
      // Answers at once and opens the files later: the sender is waiting
      const COPYDATASTRUCT* pcds = (const COPYDATASTRUCT*) lParam;
      if (pcds->dwData != COPYDATA_OPEN ||
         !IsFileList((PCWSTR) pcds->lpData, pcds->cbData))
         return(FALSE);
      PVOID pv = HeapAlloc(GetProcessHeap(), 0, pcds->cbData);
      if (pv == NULL)
         return(FALSE);
      CopyMemory(pv, pcds->lpData, pcds->cbData);
      if (!PostMessageW(hwnd, WM_APP_OPEN, 0, (LPARAM) pv)) {
         HeapFree(GetProcessHeap(), 0, pv);
         return(FALSE);
      }
      return(TRUE);
   }

   case WM_APP_OPEN:
      if (wParam == 0 && lParam != 0) {
         Frame_OpenFiles((PCWSTR) lParam);
         HeapFree(GetProcessHeap(), 0, (PVOID) lParam);
      }
      return(0);
   }
   return(DefWindowProcW(hwnd, uMsg, wParam, lParam));
}


static HWND Server_Create(HINSTANCE hinst) {

   WNDCLASSEXW wc = { sizeof(wc) };
   wc.lpfnWndProc = Server_WndProc;
   wc.hInstance = hinst;
   wc.lpszClassName = WNDCLASS_SERVER;
   RegisterClassExW(&wc);
   return(CreateWindowExW(0, WNDCLASS_SERVER, NULL, 0, 0, 0, 0, 0,
      HWND_MESSAGE, NULL, hinst, NULL));
}


// Files may arrive while the last window closes
static BOOL Server_HasFiles(HWND hwnd) {

   MSG msg;
   return(hwnd != NULL && PeekMessageW(&msg, hwnd, WM_APP_OPEN, WM_APP_OPEN,
      PM_NOREMOVE));
}


// Gives the files to the instance that has the mutex. FALSE: there is none
// any more and this process has it now (*pfServer), or the files could not be
// delivered (it runs as administrator, it hangs).
static BOOL HandOver(HANDLE hmutex, PCWSTR pszzFiles, DWORD cb,
   BOOL* pfServer) {

   *pfServer = FALSE;
   ULONGLONG ullEnd = GetTickCount64() + WAIT_SERVER;
   do {
      DWORD dw = WaitForSingleObject(hmutex, 0);
      if (dw == WAIT_OBJECT_0 || dw == WAIT_ABANDONED) {
         *pfServer = TRUE;
         return(FALSE);
      }
      HWND hwnd = FindWindowExW(HWND_MESSAGE, NULL, WNDCLASS_SERVER, NULL);
      if (hwnd != NULL) {
         DWORD dwPid = 0;
         DWORD_PTR dwResult = FALSE;
         COPYDATASTRUCT cds = { COPYDATA_OPEN, cb, (PVOID) pszzFiles };
         GetWindowThreadProcessId(hwnd, &dwPid);
         AllowSetForegroundWindow(dwPid);
         if (SendMessageTimeoutW(hwnd, WM_COPYDATA, 0, (LPARAM) &cds,
            SMTO_NORMAL, WAIT_ANSWER, &dwResult) != 0 && dwResult)
            return(TRUE);
         if (IsWindow(hwnd))
            return(FALSE);
      }
      Sleep(30);                       // it is starting, or ending
   } while (GetTickCount64() < ullEnd);
   return(FALSE);
}


///////////////////////////////////////////////////////////////////////////////


static BOOL IsSwitch(PCWSTR psz, PCWSTR pszName) {

   return((psz[0] == L'/' || psz[0] == L'-') &&
      lstrcmpiW(psz + 1, pszName) == 0);
}


int WINAPI wWinMain(HINSTANCE hinstExe, HINSTANCE hinstPrev, PWSTR pszCmdLine,
   int nShowCmd) {

   UNREFERENCED_PARAMETER(hinstPrev);
   UNREFERENCED_PARAMETER(pszCmdLine);
   UNREFERENCED_PARAMETER(nShowCmd);
   HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);

   // The files, as full paths: a running instance has its own directory
   int argc = 0;
   PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
   BOOL fRegister = FALSE, fUnregister = FALSE, fSeparate = FALSE;
   PWSTR pszzFiles = (PWSTR) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
      ((SIZE_T) argc * MAX_PATH + 2) * sizeof(WCHAR));
   if (argv == NULL || pszzFiles == NULL)
      return(1);
   DWORD cchFiles = 0;
   for (int i = 1; i < argc; i++) {
      if (IsSwitch(argv[i], L"register"))
         fRegister = TRUE;
      else if (IsSwitch(argv[i], L"unregister"))
         fUnregister = TRUE;
      else if (IsSwitch(argv[i], L"separate"))
         fSeparate = TRUE;
      else if (argv[i][0] != 0) {
         PWSTR psz = pszzFiles + cchFiles;
         DWORD cch = GetFullPathNameW(argv[i], MAX_PATH, psz, NULL);
         if (cch == 0 || cch >= MAX_PATH)
            StringCchCopyW(psz, MAX_PATH, argv[i]);
         cchFiles += lstrlenW(psz) + 1;
      }
   }
   pszzFiles[cchFiles++] = 0;
   LocalFree(argv);

   if (fUnregister || fRegister) {
      if (fUnregister) {
         MdAssoc_Unregister();
         MessageBoxW(NULL, L"Markdown files no longer open with MD Viewer.\n"
            L"You can now delete MDViewer.exe.", APP_NAME,
            MB_OK | MB_ICONINFORMATION);
      } else {
         MdAssoc_Register();
      }
      return(0);
   }

   // Started by hand: (re)register; the welcome page tells how to make MD
   // Viewer the default if Windows still sends .md files elsewhere. Started
   // from a file: only follow a moved executable.
   if (!fSeparate && (pszzFiles[0] == 0 ||
      (MdAssoc_IsRegistered() && !MdAssoc_IsCurrent())))
      MdAssoc_Register();

   HANDLE hmutex = fSeparate ? NULL : CreateMutexW(NULL, FALSE, MUTEX_INSTANCE);
   BOOL fServer = FALSE;
   if (hmutex != NULL && HandOver(hmutex, pszzFiles, cchFiles * sizeof(WCHAR),
      &fServer)) {
      CloseHandle(hmutex);
      return(0);
   }

   int nExitCode = 1;
   CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
   if (Frame_Init(hinstExe)) {
      HWND hwndServer = fServer ? Server_Create(hinstExe) : NULL;
      Frame_Start(pszzFiles, fServer);   // the server keeps the session

      MSG msg;
      while ((Frame_Any() || Server_HasFiles(hwndServer)) &&
         GetMessageW(&msg, NULL, 0, 0)) {
         if (!Frame_TranslateMessage(&msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
         }
      }
      nExitCode = 0;
      if (hwndServer != NULL)
         DestroyWindow(hwndServer);    // from now on others open themselves
   }
   CoUninitialize();
   if (fServer)
      ReleaseMutex(hmutex);
   if (hmutex != NULL)
      CloseHandle(hmutex);
   return(nExitCode);
}


//////////////////////////////// End of File //////////////////////////////////
