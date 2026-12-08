/******************************************************************************
Module:  MdImage.c
Notices: MD Viewer
Purpose: Local image support through WIC: decode on first use, keep a
         premultiplied 32bpp bitmap, paint high-quality scaled copies.
         Remote images are not fetched (their alternate text is shown).
******************************************************************************/


#include "MdInt.h"
#include <shlwapi.h>
#include <strsafe.h>


///////////////////////////////////////////////////////////////////////////////


#define MAX_IMAGE_SIDE   4096


static IWICImagingFactory* s_pFactory;    // process lifetime


static IWICImagingFactory* Factory(void) {

   if (s_pFactory == NULL) {
      HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
         CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (LPVOID*) &s_pFactory);
      if (FAILED(hr))
         s_pFactory = NULL;
   }
   return(s_pFactory);
}


///////////////////////////////////////////////////////////////////////////////


BOOL Md_ImageResolvePath(PMDDOC pdoc, PCWSTR pszSrc, PWSTR pszPath,
   int cchPath) {

   WCHAR sz[MAX_PATH * 2];
   if (pszSrc == NULL || *pszSrc == 0)
      return(FALSE);
   if (StrCmpNIW(pszSrc, L"http:", 5) == 0 ||
      StrCmpNIW(pszSrc, L"https:", 6) == 0 ||
      StrCmpNIW(pszSrc, L"data:", 5) == 0 ||
      StrCmpNIW(pszSrc, L"ftp:", 4) == 0)
      return(FALSE);

   if (StrCmpNIW(pszSrc, L"file:", 5) == 0) {
      DWORD cch = chDIMOF(sz);
      if (FAILED(PathCreateFromUrlW(pszSrc, sz, &cch, 0)))
         return(FALSE);
   } else {
      StringCchCopyW(sz, chDIMOF(sz), pszSrc);
      PWSTR p = wcspbrk(sz, L"?#");
      if (p != NULL)
         *p = 0;
      UrlUnescapeW(sz, NULL, NULL, URL_UNESCAPE_INPLACE);
      for (p = sz; *p != 0; p++) {
         if (*p == L'/')
            *p = L'\\';
      }
   }

   PCWSTR pszRel = sz;
   BOOL fRelative = PathIsRelativeW(sz);
   if (!fRelative && sz[0] == L'\\' && sz[1] != L'\\') {
      fRelative = TRUE;          // "/img/x.png": relative to the document
      while (*pszRel == L'\\')
         pszRel++;
   }
   if (fRelative) {
      WCHAR szCombined[MAX_PATH];
      if (pdoc->szBaseDir[0] == 0 ||
         PathCombineW(szCombined, pdoc->szBaseDir, pszRel) == NULL)
         return(FALSE);
      StringCchCopyW(pszPath, cchPath, szCombined);
   } else {
      StringCchCopyW(pszPath, cchPath, sz);
   }
   DWORD dwAttr = GetFileAttributesW(pszPath);
   return(dwAttr != INVALID_FILE_ATTRIBUTES &&
      !(dwAttr & FILE_ATTRIBUTE_DIRECTORY));
}


///////////////////////////////////////////////////////////////////////////////


static void LoadImageFile(PMDIMAGE pimg, PCWSTR pszPath) {

   IWICImagingFactory* pf = Factory();
   IWICBitmapDecoder* pdec = NULL;
   IWICBitmapFrameDecode* pframe = NULL;
   IWICBitmapScaler* pscaler = NULL;
   IWICFormatConverter* pconv = NULL;
   IWICBitmap* pbmp = NULL;
   IWICBitmapSource* psrc = NULL;
   UINT cx = 0, cy = 0;

   if (pf == NULL)
      return;
   HRESULT hr = IWICImagingFactory_CreateDecoderFromFilename(pf, pszPath, NULL,
      GENERIC_READ, WICDecodeMetadataCacheOnDemand, &pdec);
   if (SUCCEEDED(hr))
      hr = IWICBitmapDecoder_GetFrame(pdec, 0, &pframe);
   if (SUCCEEDED(hr))
      hr = IWICBitmapFrameDecode_GetSize(pframe, &cx, &cy);
   if (SUCCEEDED(hr)) {
      psrc = (IWICBitmapSource*) pframe;
      if (cx > MAX_IMAGE_SIDE || cy > MAX_IMAGE_SIDE) {
         double s = chMIN((double) MAX_IMAGE_SIDE / cx,
            (double) MAX_IMAGE_SIDE / cy);
         UINT cx2 = chMAX(1, (UINT) (cx * s)), cy2 = chMAX(1, (UINT) (cy * s));
         hr = IWICImagingFactory_CreateBitmapScaler(pf, &pscaler);
         if (SUCCEEDED(hr))
            hr = IWICBitmapScaler_Initialize(pscaler, psrc, cx2, cy2,
               WICBitmapInterpolationModeFant);
         if (SUCCEEDED(hr)) {
            psrc = (IWICBitmapSource*) pscaler;
            cx = cx2;
            cy = cy2;
         }
      }
   }
   if (SUCCEEDED(hr))
      hr = IWICImagingFactory_CreateFormatConverter(pf, &pconv);
   if (SUCCEEDED(hr))
      hr = IWICFormatConverter_Initialize(pconv, psrc,
         &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0.0,
         WICBitmapPaletteTypeCustom);
   if (SUCCEEDED(hr))
      hr = IWICImagingFactory_CreateBitmapFromSource(pf,
         (IWICBitmapSource*) pconv, WICBitmapCacheOnLoad, &pbmp);
   if (SUCCEEDED(hr)) {
      pimg->pBitmap = pbmp;
      pimg->cx = (int) cx;
      pimg->cy = (int) cy;
      pbmp = NULL;
   }

   if (pconv != NULL)   IWICFormatConverter_Release(pconv);
   if (pscaler != NULL) IWICBitmapScaler_Release(pscaler);
   if (pframe != NULL)  IWICBitmapFrameDecode_Release(pframe);
   if (pdec != NULL)    IWICBitmapDecoder_Release(pdec);
}


BOOL Md_ImageEnsure(PMDDOC pdoc, int iImage) {

   if (iImage < 0 || iImage >= pdoc->cImages)
      return(FALSE);
   PMDIMAGE pimg = &pdoc->pImages[iImage];
   if (!pimg->fTried) {
      WCHAR szPath[MAX_PATH * 2];
      pimg->fTried = TRUE;
      if (Md_ImageResolvePath(pdoc, pimg->pszSrc, szPath, chDIMOF(szPath)))
         LoadImageFile(pimg, szPath);
   }
   return(pimg->pBitmap != NULL && pimg->cx > 0 && pimg->cy > 0);
}


///////////////////////////////////////////////////////////////////////////////
// Images on the clipboard: "data:" URLs, the picture itself


static void AppendBase64(MDSTR* ps, const BYTE* pb, SIZE_T cb) {

   static const char s_szDigits[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
   WCHAR sz[4096];
   int cch = 0;
   for (SIZE_T i = 0; i < cb; i += 3) {
      DWORD dw = (DWORD) pb[i] << 16;
      if (i + 1 < cb) dw |= (DWORD) pb[i + 1] << 8;
      if (i + 2 < cb) dw |= pb[i + 2];
      sz[cch++] = s_szDigits[(dw >> 18) & 63];
      sz[cch++] = s_szDigits[(dw >> 12) & 63];
      sz[cch++] = (i + 1 < cb) ? s_szDigits[(dw >> 6) & 63] : L'=';
      sz[cch++] = (i + 2 < cb) ? s_szDigits[dw & 63] : L'=';
      if (cch > chDIMOF(sz) - 4) {
         MdStr_Append(ps, sz, cch);
         cch = 0;
      }
   }
   MdStr_Append(ps, sz, cch);
}


// The bytes of a PNG, JPEG or GIF file (that every program reads as they
// are); NULL for other formats, missing files and files over cbMax
static PBYTE ReadWebImage(PCWSTR pszPath, SIZE_T cbMax, SIZE_T* pcb,
   PCWSTR* ppszMime) {

   HANDLE hfile = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ |
      FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
   if (hfile == INVALID_HANDLE_VALUE)
      return(NULL);
   PBYTE pb = NULL;
   LARGE_INTEGER li;
   DWORD cbRead = 0;
   if (GetFileSizeEx(hfile, &li) && li.QuadPart >= 8 &&
      (ULONGLONG) li.QuadPart <= cbMax) {
      pb = (PBYTE) HeapAlloc(GetProcessHeap(), 0, (SIZE_T) li.QuadPart);
      if (pb != NULL && (!ReadFile(hfile, pb, (DWORD) li.QuadPart, &cbRead,
         NULL) || cbRead != (DWORD) li.QuadPart)) {
         HeapFree(GetProcessHeap(), 0, pb);
         pb = NULL;
      }
   }
   CloseHandle(hfile);
   if (pb == NULL)
      return(NULL);

   static const BYTE s_abPng[] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
   if (memcmp(pb, s_abPng, sizeof(s_abPng)) == 0)
      *ppszMime = L"image/png";
   else if (pb[0] == 0xFF && pb[1] == 0xD8 && pb[2] == 0xFF)
      *ppszMime = L"image/jpeg";
   else if (memcmp(pb, "GIF8", 4) == 0)
      *ppszMime = L"image/gif";
   else {
      HeapFree(GetProcessHeap(), 0, pb);
      return(NULL);
   }
   *pcb = cbRead;
   return(pb);
}


// The decoded bitmap as a PNG (in an HGLOBAL stream); NULL on failure
static IStream* EncodePng(IWICBitmap* pbmp) {

   IWICImagingFactory* pf = Factory();
   IStream* pstm = NULL;
   IWICBitmapEncoder* penc = NULL;
   IWICBitmapFrameEncode* pframe = NULL;
   IPropertyBag2* pprops = NULL;
   IWICFormatConverter* pconv = NULL;
   UINT cx = 0, cy = 0;
   WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;

   if (pf == NULL)
      return(NULL);
   HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &pstm);
   if (SUCCEEDED(hr))
      hr = IWICImagingFactory_CreateEncoder(pf, &GUID_ContainerFormatPng, NULL,
         &penc);
   if (SUCCEEDED(hr))
      hr = IWICBitmapEncoder_Initialize(penc, pstm, WICBitmapEncoderNoCache);
   if (SUCCEEDED(hr))
      hr = IWICBitmapEncoder_CreateNewFrame(penc, &pframe, &pprops);
   if (SUCCEEDED(hr))
      hr = IWICBitmapFrameEncode_Initialize(pframe, pprops);
   if (SUCCEEDED(hr))
      hr = IWICBitmap_GetSize(pbmp, &cx, &cy);
   if (SUCCEEDED(hr))
      hr = IWICBitmapFrameEncode_SetSize(pframe, cx, cy);
   if (SUCCEEDED(hr))
      hr = IWICBitmapFrameEncode_SetPixelFormat(pframe, &fmt);
   // The bitmap is premultiplied; PNG keeps straight alpha
   if (SUCCEEDED(hr))
      hr = IWICImagingFactory_CreateFormatConverter(pf, &pconv);
   if (SUCCEEDED(hr))
      hr = IWICFormatConverter_Initialize(pconv, (IWICBitmapSource*) pbmp,
         &fmt, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
   if (SUCCEEDED(hr))
      hr = IWICBitmapFrameEncode_WriteSource(pframe, (IWICBitmapSource*) pconv,
         NULL);
   if (SUCCEEDED(hr))
      hr = IWICBitmapFrameEncode_Commit(pframe);
   if (SUCCEEDED(hr))
      hr = IWICBitmapEncoder_Commit(penc);

   if (pconv != NULL)  IWICFormatConverter_Release(pconv);
   if (pprops != NULL) IPropertyBag2_Release(pprops);
   if (pframe != NULL) IWICBitmapFrameEncode_Release(pframe);
   if (penc != NULL)   IWICBitmapEncoder_Release(penc);
   if (FAILED(hr) && pstm != NULL) {
      IStream_Release(pstm);
      pstm = NULL;
   }
   return(pstm);
}


BOOL Md_ImageAppendDataUrl(PMDDOC pdoc, int iImage, MDSTR* ps,
   SIZE_T* pcbBudget) {

   if (!Md_ImageEnsure(pdoc, iImage))
      return(FALSE);
   PMDIMAGE pimg = &pdoc->pImages[iImage];

   // The file itself when browsers and Word read its format as it is (an
   // animated GIF stays animated), else the decoded picture as a PNG
   WCHAR szPath[MAX_PATH * 2];
   PCWSTR pszMime = L"image/png";
   SIZE_T cb = 0;
   PBYTE pbFile = NULL;
   if (!pimg->fBuiltIn &&
      Md_ImageResolvePath(pdoc, pimg->pszSrc, szPath, chDIMOF(szPath)))
      pbFile = ReadWebImage(szPath, *pcbBudget, &cb, &pszMime);

   IStream* pstm = NULL;
   HGLOBAL hg = NULL;
   const BYTE* pb = pbFile;
   if (pb == NULL) {
      pstm = EncodePng(pimg->pBitmap);
      STATSTG stat;
      if (pstm != NULL && SUCCEEDED(IStream_Stat(pstm, &stat, STATFLAG_NONAME)) &&
         SUCCEEDED(GetHGlobalFromStream(pstm, &hg))) {
         cb = (SIZE_T) stat.cbSize.QuadPart;
         pb = (const BYTE*) GlobalLock(hg);
      }
   }

   BOOL fOk = (pb != NULL && cb > 0 && cb <= *pcbBudget);
   __try {                            // MdStr_Append raises when out of memory
      if (fOk) {
         MdStr_Append(ps, L"data:", 5);
         MdStr_Append(ps, pszMime, lstrlenW(pszMime));
         MdStr_Append(ps, L";base64,", 8);
         AppendBase64(ps, pb, cb);
         *pcbBudget -= cb;
      }
   }
   __finally {
      if (pstm != NULL) {
         if (pb != NULL)
            GlobalUnlock(hg);
         IStream_Release(pstm);
      }
      if (pbFile != NULL)
         HeapFree(GetProcessHeap(), 0, pbFile);
   }
   return(fOk);
}


///////////////////////////////////////////////////////////////////////////////


static HBITMAP MakeScaledBitmap(IWICBitmapSource* psrc, int cxSrc, int cySrc,
   int cx, int cy) {

   IWICImagingFactory* pf = Factory();
   IWICBitmapScaler* pscaler = NULL;
   HBITMAP hbm = NULL;
   PVOID pvBits = NULL;

   if (pf == NULL)
      return(NULL);
   if (cx != cxSrc || cy != cySrc) {
      if (FAILED(IWICImagingFactory_CreateBitmapScaler(pf, &pscaler)))
         return(NULL);
      if (FAILED(IWICBitmapScaler_Initialize(pscaler, psrc, cx, cy,
         WICBitmapInterpolationModeFant))) {
         IWICBitmapScaler_Release(pscaler);
         return(NULL);
      }
      psrc = (IWICBitmapSource*) pscaler;
   }

   BITMAPINFO bmi = { 0 };
   bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
   bmi.bmiHeader.biWidth = cx;
   bmi.bmiHeader.biHeight = -cy;        // top-down
   bmi.bmiHeader.biPlanes = 1;
   bmi.bmiHeader.biBitCount = 32;
   bmi.bmiHeader.biCompression = BI_RGB;
   hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
   if (hbm != NULL) {
      if (FAILED(IWICBitmapSource_CopyPixels(psrc, NULL, cx * 4, cx * 4 * cy,
         (BYTE*) pvBits))) {
         DeleteObject(hbm);
         hbm = NULL;
      }
   }
   if (pscaler != NULL)
      IWICBitmapScaler_Release(pscaler);
   return(hbm);
}


// Printers: many drivers cannot alpha blend, and the image at the device
// resolution would be huge. The image, at most at its natural size and
// composed over the white paper, is stretched by the device.
static void PrintImage(HDC hdc, PMDIMAGE pimg, int x, int y, int cx, int cy) {

   int cxSrc = cx, cySrc = cy;
   if (cx > pimg->cx) {
      cxSrc = pimg->cx;
      cySrc = pimg->cy;
   }
   HBITMAP hbm = MakeScaledBitmap((IWICBitmapSource*) pimg->pBitmap,
      pimg->cx, pimg->cy, cxSrc, cySrc);
   if (hbm == NULL)
      return;
   DIBSECTION ds;
   if (GetObjectW(hbm, sizeof(ds), &ds) == sizeof(ds)) {
      PBYTE pb = (PBYTE) ds.dsBm.bmBits;
      for (SIZE_T i = 0, n = (SIZE_T) cxSrc * cySrc; i < n; i++, pb += 4) {
         BYTE bPaper = (BYTE) (255 - pb[3]);    // premultiplied over white
         pb[0] = (BYTE) (pb[0] + bPaper);
         pb[1] = (BYTE) (pb[1] + bPaper);
         pb[2] = (BYTE) (pb[2] + bPaper);
         pb[3] = 0;
      }
      BITMAPINFO bmi = { 0 };
      bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
      bmi.bmiHeader.biWidth = cxSrc;
      bmi.bmiHeader.biHeight = -cySrc;
      bmi.bmiHeader.biPlanes = 1;
      bmi.bmiHeader.biBitCount = 32;
      bmi.bmiHeader.biCompression = BI_RGB;
      int nMode = SetStretchBltMode(hdc, HALFTONE);
      SetBrushOrgEx(hdc, 0, 0, NULL);
      StretchDIBits(hdc, x, y, cx, cy, 0, 0, cxSrc, cySrc, ds.dsBm.bmBits,
         &bmi, DIB_RGB_COLORS, SRCCOPY);
      SetStretchBltMode(hdc, nMode);
   }
   DeleteObject(hbm);
}


void Md_ImagePaint(HDC hdc, PMDDOC pdoc, int iImage, int x, int y, int cx,
   int cy) {

   if (iImage < 0 || iImage >= pdoc->cImages || cx <= 0 || cy <= 0)
      return;
   PMDIMAGE pimg = &pdoc->pImages[iImage];
   if (pimg->pBitmap == NULL)
      return;
   if (GetDeviceCaps(hdc, TECHNOLOGY) == DT_RASPRINTER) {
      PrintImage(hdc, pimg, x, y, cx, cy);
      return;
   }
   if (pimg->hbm == NULL || pimg->cxBmp != cx || pimg->cyBmp != cy) {
      if (pimg->hbm != NULL)
         DeleteObject(pimg->hbm);
      pimg->hbm = MakeScaledBitmap((IWICBitmapSource*) pimg->pBitmap,
         pimg->cx, pimg->cy, cx, cy);
      pimg->cxBmp = cx;
      pimg->cyBmp = cy;
   }
   if (pimg->hbm == NULL)
      return;

   HDC hdcMem = CreateCompatibleDC(hdc);
   HGDIOBJ hbmOld = SelectObject(hdcMem, pimg->hbm);
   BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
   GdiAlphaBlend(hdc, x, y, cx, cy, hdcMem, 0, 0, cx, cy, bf);
   SelectObject(hdcMem, hbmOld);
   DeleteDC(hdcMem);
}


BOOL MdDoc_SetImageIcon(PMDDOC pdoc, PCWSTR pszSrc, HICON hicon) {

   IWICImagingFactory* pf = Factory();
   IWICBitmap* pbmpIcon = NULL;
   IWICFormatConverter* pconv = NULL;
   IWICBitmap* pbmp = NULL;
   UINT cx = 0, cy = 0;
   BOOL fUsed = FALSE;

   if (pdoc == NULL || pf == NULL || hicon == NULL)
      return(FALSE);
   HRESULT hr = IWICImagingFactory_CreateBitmapFromHICON(pf, hicon, &pbmpIcon);
   if (SUCCEEDED(hr))
      hr = IWICImagingFactory_CreateFormatConverter(pf, &pconv);
   if (SUCCEEDED(hr))
      hr = IWICFormatConverter_Initialize(pconv, (IWICBitmapSource*) pbmpIcon,
         &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0.0,
         WICBitmapPaletteTypeCustom);
   if (SUCCEEDED(hr))
      hr = IWICImagingFactory_CreateBitmapFromSource(pf,
         (IWICBitmapSource*) pconv, WICBitmapCacheOnLoad, &pbmp);
   if (SUCCEEDED(hr))
      hr = IWICBitmap_GetSize(pbmp, &cx, &cy);
   if (SUCCEEDED(hr) && cx > 0 && cy > 0) {
      for (int i = 0; i < pdoc->cImages; i++) {
         PMDIMAGE pimg = &pdoc->pImages[i];
         if (pimg->pBitmap != NULL || lstrcmpiW(pimg->pszSrc, pszSrc) != 0)
            continue;
         IWICBitmap_AddRef(pbmp);
         pimg->pBitmap = pbmp;
         pimg->cx = (int) cx;
         pimg->cy = (int) cy;
         pimg->fTried = TRUE;
         pimg->fBuiltIn = TRUE;
         fUsed = TRUE;
      }
   }

   if (pbmp != NULL)     IWICBitmap_Release(pbmp);
   if (pconv != NULL)    IWICFormatConverter_Release(pconv);
   if (pbmpIcon != NULL) IWICBitmap_Release(pbmpIcon);
   return(fUsed);
}


void Md_ImageRelease(PMDIMAGE pimg) {

   if (pimg->pBitmap != NULL)
      IWICBitmap_Release(pimg->pBitmap);
   if (pimg->hbm != NULL)
      DeleteObject(pimg->hbm);
   pimg->pBitmap = NULL;
   pimg->hbm = NULL;
}


//////////////////////////////// End of File //////////////////////////////////
