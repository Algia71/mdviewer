/******************************************************************************
Module:  CmnHdr.h
Notices: MD Viewer
Purpose: Common header included by every module, in the spirit of Jeffrey
         Richter's CmnHdr.h: target platform, Unicode build, warning level
         and a handful of helper macros.
******************************************************************************/


#pragma once   // Include this header file once per compilation unit


//////////////////////// Windows Version Build Option /////////////////////////


#ifndef _WIN32_WINNT
#define _WIN32_WINNT    0x0A00      // Windows 10
#endif
#ifndef WINVER
#define WINVER          0x0A00
#endif


//////////////////////////// Unicode Build Option /////////////////////////////


#ifndef UNICODE
#define UNICODE
#endif

#ifndef _UNICODE
#define _UNICODE
#endif


///////////////////////// Include Windows Definitions /////////////////////////


#define STRICT
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS

#pragma warning(push, 3)
#include <windows.h>
#include <windowsx.h>
#pragma warning(pop)

// nonstandard extension used: nameless struct/union
#pragma warning(disable: 4201)
// conditional expression is constant (do/while(0) style macros)
#pragma warning(disable: 4127)


////////////////////////////// chDIMOF Macro //////////////////////////////////


// Returns the number of elements in an array
#define chDIMOF(Array) (sizeof(Array) / sizeof(Array[0]))


///////////////////////////// chINRANGE Macro /////////////////////////////////


// Returns TRUE if a number is between two others
#define chINRANGE(low, Num, High) (((low) <= (Num)) && ((Num) <= (High)))


////////////////////////// chMIN / chMAX / chCLAMP ////////////////////////////


#define chMIN(a, b)          (((a) < (b)) ? (a) : (b))
#define chMAX(a, b)          (((a) > (b)) ? (a) : (b))
#define chCLAMP(x, lo, hi)   chMIN(chMAX((x), (lo)), (hi))


//////////////////////////////// chMSG Macro //////////////////////////////////


// Use: #pragma chMSG(Fix this later)
#define chSTR2(x)    #x
#define chSTR(x)     chSTR2(x)
#define chMSG(desc)  message(__FILE__ "(" chSTR(__LINE__) "):" #desc)


/////////////////////////// Quick MessageBox Macro ////////////////////////////


static __inline void chMB(PCSTR szMsg) {
   MessageBoxA(GetActiveWindow(), szMsg, "MD Viewer", MB_OK);
}


//////////////////////////// Assert/Verify Macros /////////////////////////////


static __inline void chFAIL(PCSTR szMsg) {
   chMB(szMsg);
   DebugBreak();
}

#ifdef _DEBUG
#define chASSERT(x) if (!(x)) chFAIL(__FILE__ "(" chSTR(__LINE__) "): " #x)
#else
#define chASSERT(x)
#endif

#ifdef _DEBUG
#define chVERIFY(x) chASSERT(x)
#else
#define chVERIFY(x) (x)
#endif


//////////////////////////////// End of File //////////////////////////////////
