/******************************************************************************
Module:  Gfx.h
Notices: MD Viewer
Purpose: Anti-aliased rounded shapes for the overlays drawn over the document.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"


///////////////////////////////////////////////////////////////////////////////


// Rounded rectangle blended over hdcDst with bAlpha, optionally with
// centered text
void Gfx_BlendRoundRect(HDC hdcDst, const RECT* prc, int nRadius,
   COLORREF crFill, BYTE bAlpha, PCWSTR pszText, HFONT hfont, COLORREF crText);

// Opaque rounded rectangle with a border of cxBorder pixels
void Gfx_RoundPanel(HDC hdcDst, const RECT* prc, int nRadius,
   COLORREF crFill, COLORREF crBorder, int cxBorder);


//////////////////////////////// End of File //////////////////////////////////
