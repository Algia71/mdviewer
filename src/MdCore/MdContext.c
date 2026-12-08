/******************************************************************************
Module:  MdContext.c
Notices: MD Viewer
Purpose: Rendering context: color themes, font faces and the font cache.
******************************************************************************/


#include "MdInt.h"
#include <strsafe.h>


///////////////////////////////////////////////////////////////////////////////


static const COLORREF s_acrLight[MDC_COUNT] = {
   RGB(0xFF, 0xFF, 0xFF),     // MDC_BG
   RGB(0x1F, 0x23, 0x28),     // MDC_TEXT
   RGB(0x59, 0x63, 0x6E),     // MDC_MUTED
   RGB(0x1F, 0x23, 0x28),     // MDC_HEADING
   RGB(0x09, 0x69, 0xDA),     // MDC_LINK
   RGB(0xD1, 0xD9, 0xE0),     // MDC_BORDER
   RGB(0xF6, 0xF8, 0xFA),     // MDC_CODEBG
   RGB(0xEF, 0xF1, 0xF3),     // MDC_INLINECODEBG
   RGB(0xD1, 0xD9, 0xE0),     // MDC_QUOTEBAR
   RGB(0xF6, 0xF8, 0xFA),     // MDC_TABLEALT
   RGB(0x09, 0x69, 0xDA),     // MDC_ACCENT
   RGB(0xFF, 0xFF, 0xFF),     // MDC_ACCENTTEXT
   RGB(0x8C, 0x95, 0x9F),     // MDC_THUMB
   RGB(0xBB, 0xDE, 0xFF),     // MDC_SELECTION
   RGB(0xCF, 0x22, 0x2E),     // MDC_SYN_KEYWORD
   RGB(0x0A, 0x30, 0x69),     // MDC_SYN_STRING
   RGB(0x59, 0x63, 0x6E),     // MDC_SYN_COMMENT
   RGB(0x05, 0x50, 0xAE),     // MDC_SYN_NUMBER
   RGB(0x11, 0x63, 0x29),     // MDC_SYN_TAG
   RGB(0x05, 0x50, 0xAE),     // MDC_SYN_ATTR
   RGB(0x95, 0x38, 0x00),     // MDC_SYN_META
   RGB(0x11, 0x63, 0x29),     // MDC_SYN_ADD
   RGB(0x82, 0x07, 0x1E),     // MDC_SYN_DEL
   RGB(0xFF, 0xE8, 0x6B),     // MDC_FIND
   RGB(0xFF, 0x9F, 0x43),     // MDC_FINDCURRENT
   RGB(0x1F, 0x23, 0x28),     // MDC_FINDTEXT
};

static const COLORREF s_acrDark[MDC_COUNT] = {
   RGB(0x0D, 0x11, 0x17),     // MDC_BG
   RGB(0xE6, 0xED, 0xF3),     // MDC_TEXT
   RGB(0x91, 0x98, 0xA1),     // MDC_MUTED
   RGB(0xF0, 0xF6, 0xFC),     // MDC_HEADING
   RGB(0x44, 0x93, 0xF8),     // MDC_LINK
   RGB(0x3D, 0x44, 0x4D),     // MDC_BORDER
   RGB(0x15, 0x1B, 0x23),     // MDC_CODEBG
   RGB(0x26, 0x2C, 0x36),     // MDC_INLINECODEBG
   RGB(0x3D, 0x44, 0x4D),     // MDC_QUOTEBAR
   RGB(0x15, 0x1B, 0x23),     // MDC_TABLEALT
   RGB(0x1F, 0x6F, 0xEB),     // MDC_ACCENT
   RGB(0xFF, 0xFF, 0xFF),     // MDC_ACCENTTEXT
   RGB(0x6E, 0x76, 0x81),     // MDC_THUMB
   RGB(0x1F, 0x4A, 0x7E),     // MDC_SELECTION
   RGB(0xFF, 0x7B, 0x72),     // MDC_SYN_KEYWORD
   RGB(0xA5, 0xD6, 0xFF),     // MDC_SYN_STRING
   RGB(0x91, 0x98, 0xA1),     // MDC_SYN_COMMENT
   RGB(0x79, 0xC0, 0xFF),     // MDC_SYN_NUMBER
   RGB(0x7E, 0xE7, 0x87),     // MDC_SYN_TAG
   RGB(0x79, 0xC0, 0xFF),     // MDC_SYN_ATTR
   RGB(0xFF, 0xA6, 0x57),     // MDC_SYN_META
   RGB(0x7E, 0xE7, 0x87),     // MDC_SYN_ADD
   RGB(0xFF, 0xA1, 0x98),     // MDC_SYN_DEL
   RGB(0xF2, 0xCC, 0x60),     // MDC_FIND
   RGB(0xFF, 0x9F, 0x43),     // MDC_FINDCURRENT
   RGB(0x1F, 0x23, 0x28),     // MDC_FINDTEXT
};


///////////////////////////////////////////////////////////////////////////////


static int CALLBACK EnumFaceProc(const LOGFONTW* plf, const TEXTMETRICW* ptm,
   DWORD dwType, LPARAM lParam) {

   UNREFERENCED_PARAMETER(plf);
   UNREFERENCED_PARAMETER(ptm);
   UNREFERENCED_PARAMETER(dwType);
   *(BOOL*) lParam = TRUE;
   return(0);
}


static BOOL FaceExists(HDC hdc, PCWSTR pszFace) {

   LOGFONTW lf = { 0 };
   BOOL fFound = FALSE;
   lf.lfCharSet = DEFAULT_CHARSET;
   StringCchCopyW(lf.lfFaceName, chDIMOF(lf.lfFaceName), pszFace);
   EnumFontFamiliesExW(hdc, &lf, EnumFaceProc, (LPARAM) &fFound, 0);
   return(fFound);
}


///////////////////////////////////////////////////////////////////////////////


static void ResetFonts(PMDCONTEXT pctx) {

   SelectObject(pctx->hdc, GetStockObject(SYSTEM_FONT));
   for (int i = 0; i < pctx->cFonts; i++)
      DeleteObject(pctx->aFonts[i].hfont);
   pctx->cFonts = 0;
}


void MdCtx_Init(PMDCONTEXT pctx) {

   MdCtx_InitDevice(pctx, NULL);
}


void MdCtx_InitDevice(PMDCONTEXT pctx, HDC hdcDevice) {

   ZeroMemory(pctx, sizeof(*pctx));
   if (hdcDevice != NULL) {
      pctx->hdc = hdcDevice;
      pctx->fDeviceDC = TRUE;
   } else {
      pctx->hdc = CreateCompatibleDC(NULL);

      // A memory DC starts with a 1bpp bitmap, where GDI measures text
      // without ClearType: give it a 32bpp surface so widths match the
      // painting
      BITMAPINFO bmi = { 0 };
      PVOID pvBits = NULL;
      bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
      bmi.bmiHeader.biWidth = 1;
      bmi.bmiHeader.biHeight = 1;
      bmi.bmiHeader.biPlanes = 1;
      bmi.bmiHeader.biBitCount = 32;
      bmi.bmiHeader.biCompression = BI_RGB;
      pctx->hbmMeasure = CreateDIBSection(pctx->hdc, &bmi, DIB_RGB_COLORS,
         &pvBits, NULL, 0);
      if (pctx->hbmMeasure != NULL)
         pctx->hbmMeasureOld = SelectObject(pctx->hdc, pctx->hbmMeasure);
   }

   StringCchCopyW(pctx->szFace[MDFACE_TEXT], LF_FACESIZE, L"Segoe UI");
   StringCchCopyW(pctx->szFace[MDFACE_CODE], LF_FACESIZE,
      FaceExists(pctx->hdc, L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas");
   StringCchCopyW(pctx->szFace[MDFACE_SYMBOL], LF_FACESIZE,
      L"Segoe UI Symbol");

   // On the screen GDI makes semibold text by emboldening Segoe UI; printer
   // drivers may drop that (Microsoft Print to PDF does): the real face
   if (pctx->fDeviceDC && FaceExists(pctx->hdc, L"Segoe UI Semibold"))
      StringCchCopyW(pctx->szSemibold, LF_FACESIZE, L"Segoe UI Semibold");

   MdCtx_SetTheme(pctx, FALSE);
   MdCtx_SetScale(pctx, 1.0);
}


void MdCtx_Destroy(PMDCONTEXT pctx) {

   ResetFonts(pctx);
   if (pctx->hdc != NULL && !pctx->fDeviceDC) {
      if (pctx->hbmMeasure != NULL)
         SelectObject(pctx->hdc, pctx->hbmMeasureOld);
      DeleteDC(pctx->hdc);
   }
   if (pctx->hbmMeasure != NULL)
      DeleteObject(pctx->hbmMeasure);
   pctx->hbmMeasure = NULL;
   pctx->hdc = NULL;
}


void MdCtx_SetScale(PMDCONTEXT pctx, double dScale) {

   ResetFonts(pctx);
   pctx->dScale = dScale;
   pctx->nEm = chMAX(6, (int) (MD_BASE_EM * dScale + 0.5));
}


void MdCtx_SetTheme(PMDCONTEXT pctx, BOOL fDark) {

   pctx->fDark = fDark;
   CopyMemory(pctx->acr, fDark ? s_acrDark : s_acrLight, sizeof(pctx->acr));
}


///////////////////////////////////////////////////////////////////////////////


int MdCtx_Font(PMDCONTEXT pctx, int nFace, int nPx, int nStyle) {

   nPx = chMAX(nPx, 4);
   for (int i = 0; i < pctx->cFonts; i++) {
      PMDFONT pf = &pctx->aFonts[i];
      if (pf->bFace == nFace && pf->nPx == nPx && pf->bStyle == nStyle)
         return(i);
   }
   if (pctx->cFonts >= MD_MAXFONTS)
      return(0);

   LOGFONTW lf = { 0 };
   lf.lfHeight = -nPx;
   lf.lfWeight = (nStyle & MDS_BOLD) ?
      ((nFace == MDFACE_CODE) ? FW_BOLD : FW_SEMIBOLD) : FW_NORMAL;
   lf.lfItalic = (BYTE) ((nStyle & MDS_ITALIC) != 0);
   lf.lfStrikeOut = (BYTE) ((nStyle & MDS_STRIKE) != 0);
   lf.lfCharSet = DEFAULT_CHARSET;
   lf.lfOutPrecision = OUT_TT_PRECIS;
   lf.lfQuality = CLEARTYPE_NATURAL_QUALITY;
   lf.lfPitchAndFamily = (BYTE) ((nFace == MDFACE_CODE) ?
      (FIXED_PITCH | FF_MODERN) : (DEFAULT_PITCH | FF_SWISS));
   StringCchCopyW(lf.lfFaceName, LF_FACESIZE, pctx->szFace[nFace]);
   if (nFace == MDFACE_TEXT && (nStyle & MDS_BOLD) && pctx->szSemibold[0] != 0)
      StringCchCopyW(lf.lfFaceName, LF_FACESIZE, pctx->szSemibold);

   PMDFONT pf = &pctx->aFonts[pctx->cFonts];
   pf->hfont = CreateFontIndirectW(&lf);
   pf->bFace = (BYTE) nFace;
   pf->bStyle = (BYTE) nStyle;
   pf->nPx = nPx;

   TEXTMETRICW tm;
   SIZE size;
   SelectObject(pctx->hdc, pf->hfont);
   GetTextMetricsW(pctx->hdc, &tm);
   GetTextExtentPoint32W(pctx->hdc, L" ", 1, &size);
   pf->nAscent = tm.tmAscent;
   pf->nDescent = tm.tmDescent;
   pf->cxSpace = size.cx;
   pf->nCapHeight = tm.tmAscent * 2 / 3;
   BYTE abOtm[2048];
   UINT cbOtm = GetOutlineTextMetricsW(pctx->hdc, 0, NULL);
   if (cbOtm >= sizeof(OUTLINETEXTMETRICW) && cbOtm <= sizeof(abOtm) &&
      GetOutlineTextMetricsW(pctx->hdc, cbOtm, (POUTLINETEXTMETRICW) abOtm)) {
      UINT nCap = ((POUTLINETEXTMETRICW) abOtm)->otmsCapEmHeight;
      if (nCap > 0 && (int) nCap <= tm.tmAscent)
         pf->nCapHeight = (int) nCap;
   }
   return(pctx->cFonts++);
}


//////////////////////////////// End of File //////////////////////////////////
