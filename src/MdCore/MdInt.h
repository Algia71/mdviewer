/******************************************************************************
Module:  MdInt.h
Notices: MD Viewer
Purpose: Internal definitions shared by the MdCore modules.
******************************************************************************/


#pragma once

#include "MdCore.h"


///////////////////////////////////////////////////////////////////////////////
// Memory: every allocation raises an exception on failure
// (HEAP_GENERATE_EXCEPTIONS); callers catch it with SEH at the API boundary.


PVOID Md_Alloc(HANDLE hheap, SIZE_T cb);
PVOID Md_ReAlloc(HANDLE hheap, PVOID pv, SIZE_T cb);
void  Md_Free(HANDLE hheap, PVOID pv);
void  Md_Grow(HANDLE hheap, PVOID* ppv, int* pcMax, int cNeeded, SIZE_T cbElem);
PWSTR Md_StrDup(HANDLE hheap, PCWSTR pch, int cch);

// The value stored for psz (it stays valid until the next Md_HashAdd), or NULL
int*  Md_HashFind(const MDSTRHASH* ph, PCWSTR psz);
void  Md_HashAdd(HANDLE hheap, PMDSTRHASH ph, PCWSTR psz, int iValue);


///////////////////////////////////////////////////////////////////////////////
// Growable string


typedef struct {
   HANDLE hheap;
   PWSTR  p;
   int    cch, cchMax;
} MDSTR;

void MdStr_Init(MDSTR* ps, HANDLE hheap);
void MdStr_Append(MDSTR* ps, PCWSTR pch, int cch);
void MdStr_AppendCh(MDSTR* ps, WCHAR ch);
void MdStr_Free(MDSTR* ps);


///////////////////////////////////////////////////////////////////////////////
// Characters


BOOL Md_IsAsciiPunct(WCHAR ch);
BOOL Md_IsPunct(WCHAR ch);
BOOL Md_IsUnicodeWs(WCHAR ch);
BOOL Md_IsAsciiAlpha(WCHAR ch);
BOOL Md_IsAsciiAlnum(WCHAR ch);
BOOL Md_InSet(WCHAR ch, PCWSTR pszSet);
BOOL Md_StartsWithI(PCWSTR pch, int cch, PCWSTR pszPrefix);
BOOL Md_IsBlank(PCWSTR pch, int cch);
int  Md_DecodeEntity(PCWSTR pch, int cch, PWSTR pszOut, int* pcchOut);
PWSTR Md_DecodeBytes(HANDLE hheap, const BYTE* pb, DWORD cb, int* pcch);
void Md_AppendUnescaped(MDSTR* ps, PCWSTR pch, int cch);


///////////////////////////////////////////////////////////////////////////////
// HTML tag scanning


#define HTK_OPEN      1
#define HTK_CLOSE     2
#define HTK_COMMENT   3
#define HTK_OTHER     4

typedef struct {
   int    nKind;
   PCWSTR pchName;
   int    cchName;
} HTMLTAG;

int   Md_ScanHtmlTag(PCWSTR pch, int cch, HTMLTAG* ptag);
BOOL  Md_TagIs(const HTMLTAG* ptag, PCWSTR pszName);
PWSTR Md_HtmlAttr(HANDLE hheap, PCWSTR pchTag, int cchTag, PCWSTR pszName);


///////////////////////////////////////////////////////////////////////////////
// Document services


int   Md_AddLink(PMDDOC pdoc, PCWSTR pszUrl);
int   Md_AddImage(PMDDOC pdoc, PCWSTR pszSrc);
void  Md_AddRef(PMDDOC pdoc, PCWSTR pchLabel, int cchLabel, PCWSTR pszUrl);
BOOL  Md_LookupRef(PMDDOC pdoc, PCWSTR pchLabel, int cchLabel, PCWSTR* ppszUrl);

PMDBLOCK Md_ParseBlocks(PMDDOC pdoc, PCWSTR pch, int cch);
void  Md_ParseInlines(PMDDOC pdoc, PMDBLOCK pb, PCWSTR pch, int cch);
int   Md_ParseRefDefs(PMDDOC pdoc, PCWSTR pch, int cch);
int   Md_ScanLinkLabel(PCWSTR pch, int cch, int i);
void  Md_Highlight(PMDDOC pdoc, PMDBLOCK pb);

int   MdLayout_FirstVisible(PMDLAYOUT play, int y);
BOOL  Md_ItemSpan(const MDITEM* pi, const MDPOS* ps, const MDPOS* pe,
   int* pi0, int* pi1);

BOOL  Md_ImageEnsure(PMDDOC pdoc, int iImage);
BOOL  Md_ImageResolvePath(PMDDOC pdoc, PCWSTR pszSrc, PWSTR pszPath,
   int cchPath);
void  Md_ImagePaint(HDC hdc, PMDDOC pdoc, int iImage, int x, int y, int cx, int cy);
void  Md_ImageRelease(PMDIMAGE pimg);
// Appends the picture as a "data:" URL (for HTML on the clipboard), taking
// its size from *pcbBudget; FALSE (nothing appended) if it is not loaded or
// does not fit the budget
BOOL  Md_ImageAppendDataUrl(PMDDOC pdoc, int iImage, MDSTR* ps,
   SIZE_T* pcbBudget);


//////////////////////////////// End of File //////////////////////////////////
