/******************************************************************************
Module:  MdCore.h
Notices: MD Viewer
Purpose: Public interface of the MdCore static library: Markdown document
         model and parser, GDI layout engine and painter.
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"
#include <wincodec.h>


///////////////////////////////////////////////////////////////////////////////
// Inline runs: the flattened inline content of a paragraph-like block


#define MDF_BOLD     0x0001
#define MDF_ITALIC   0x0002
#define MDF_STRIKE   0x0004
#define MDF_CODE     0x0008

typedef enum {
   MDR_TEXT,
   MDR_BREAK,
   MDR_IMAGE
} MDRUNTYPE;

typedef struct {
   BYTE   bType;         // MDRUNTYPE
   WORD   wFlags;        // MDF_*
   int    iLink;         // index into MDDOC.ppszLinks, -1 if none
   int    iImage;        // MDR_IMAGE: index into MDDOC.pImages
   PCWSTR pch;           // text (MDR_IMAGE: alternate text)
   int    cch;
} MDRUN, *PMDRUN;


///////////////////////////////////////////////////////////////////////////////
// Blocks


typedef enum {
   MDB_DOCUMENT,
   MDB_QUOTE,
   MDB_LIST,
   MDB_ITEM,
   MDB_PARAGRAPH,
   MDB_HEADING,
   MDB_CODE,
   MDB_HTML,
   MDB_HR,
   MDB_TABLE,
   MDB_ROW,
   MDB_CELL
} MDBLOCKTYPE;

#define MDALIGN_NONE     0
#define MDALIGN_LEFT     1
#define MDALIGN_CENTER   2
#define MDALIGN_RIGHT    3

typedef struct MDBLOCK MDBLOCK, *PMDBLOCK;

struct MDBLOCK {
   MDBLOCKTYPE type;
   PMDBLOCK    pParent, pFirst, pLast, pPrev, pNext;
   int         nOrdinal;            // pre-order index, used for anchoring

   PWSTR       pszText;             // raw content (paragraph, heading, code...)
   int         cchText, cchTextMax;
   PMDRUN      pRuns;               // parsed inline content
   int         cRuns;

   int         nLevel;              // heading: 1..6
   PWSTR       pszSlug;             // heading: anchor name

   BOOL        fOrdered;            // list / item
   BOOL        fTight;
   int         nStart;
   WCHAR       chMarker;
   int         nMarkerOffset, nPadding;
   int         nTask;               // item: -1 none, 0 open, 1 done

   BOOL        fFenced;             // code
   WCHAR       chFence;
   int         cchFence, nFenceOffset;
   PWSTR       pszLang;
   PBYTE       pbColors;            // syntax color (MDCOLOR) per WCHAR

   int         nHtmlType;           // html block kind (1..7)
   BOOL        fHidden;             // not rendered

   int         cCols;               // table
   PBYTE       pbAlign;             // MDALIGN_* per column
   BOOL        fHeader;             // row: header row

   int         nStartLine;          // source lines (1-based, inclusive)
   int         nEndLine;
   int         nLastOrdinal;        // last ordinal in this subtree

   BOOL        fOpen;               // parser bookkeeping
   BOOL        fLastLineBlank;
};


///////////////////////////////////////////////////////////////////////////////
// Document


typedef struct {
   PWSTR        pszSrc;
   BOOL         fTried;              // load attempted
   IWICBitmap*  pBitmap;             // decoded image (32bppPBGRA)
   int          cx, cy;              // natural size
   int          cxWant, cyWant;      // <img width height> (CSS pixels), or 0
   BOOL         fMiddle;             // <img align="middle">: centered on text
   BOOL         fBuiltIn;            // supplied by the application: not copied
   HBITMAP      hbm;                 // scaled copy for painting
   int          cxBmp, cyBmp;
} MDIMAGE, *PMDIMAGE;

typedef struct {
   PWSTR pszLabel;                   // normalized label
   PWSTR pszUrl;
} MDREFDEF, *PMDREFDEF;

// String -> int map (ordinal comparison, open addressing); keys are not owned
typedef struct {
   PCWSTR psz;
   int    iValue;
} MDHASHSLOT, *PMDHASHSLOT;

typedef struct {
   PMDHASHSLOT pSlots;
   int         cSlots;               // a power of two, or 0
   int         c;
} MDSTRHASH, *PMDSTRHASH;

typedef struct {
   HANDLE     hheap;                 // private heap: the whole document lives here
   PWSTR      pszSource;             // original text (UTF-16)
   int        cchSource;
   PMDBLOCK   pRoot;
   PMDBLOCK*  ppBlocks;              // blocks indexed by ordinal
   int        cBlocks;
   PWSTR*     ppszLinks;   int cLinks,  cLinksMax;
   PMDIMAGE   pImages;     int cImages, cImagesMax;
   PMDREFDEF  pRefs;       int cRefs,   cRefsMax;
   MDSTRHASH  hashRefs;              // normalized label -> index into pRefs
   WCHAR     szBaseDir[MAX_PATH];
} MDDOC, *PMDDOC;

PMDDOC  MdDoc_FromBytes(const BYTE* pb, DWORD cb, PCWSTR pszBaseDir);
PMDDOC  MdDoc_FromText(PCWSTR pch, int cch, PCWSTR pszBaseDir);
void    MdDoc_Destroy(PMDDOC pdoc);
PCWSTR  MdDoc_LinkUrl(PMDDOC pdoc, int iLink);
// Supplies the images the document references by a name instead of a file
// (e.g. "mdviewer:icon" on the welcome page); FALSE if none does
BOOL    MdDoc_SetImageIcon(PMDDOC pdoc, PCWSTR pszSrc, HICON hicon);
int     MdDoc_FindHeading(PMDDOC pdoc, PCWSTR pszSlug);   // returns ordinal or -1


///////////////////////////////////////////////////////////////////////////////
// Positions and selection: a position is (leaf block ordinal, run, char).
// Code blocks use iRun == 0 and ich as an offset into pszText.


typedef struct {
   int nOrdinal, iRun, ich;
} MDPOS, *PMDPOS;

int  MdPos_Compare(const MDPOS* p1, const MDPOS* p2);
void MdDoc_WordRange(PMDDOC pdoc, const MDPOS* ppos, PMDPOS pStart, PMDPOS pEnd);
void MdDoc_BlockRange(PMDDOC pdoc, const MDPOS* ppos, PMDPOS pStart, PMDPOS pEnd);
// The whole table around ppos; FALSE if ppos is not in a table
BOOL MdDoc_TableRange(PMDDOC pdoc, const MDPOS* ppos, PMDPOS pStart, PMDPOS pEnd);
void MdDoc_AllRange(PMDDOC pdoc, PMDPOS pStart, PMDPOS pEnd);

// Puts the selection on the clipboard: HTML + plain text, or Markdown source
BOOL MdExport_ToClipboard(HWND hwnd, PMDDOC pdoc, const MDPOS* pStart,
   const MDPOS* pEnd, BOOL fMarkdownSource);


///////////////////////////////////////////////////////////////////////////////
// Find: case-insensitive matches of the displayed text, in document order
// (never across blocks or line breaks)


typedef struct {
   MDPOS posStart, posEnd;
} MDRANGE, *PMDRANGE;

#define MDFIND_MAX   100000          // matches beyond this are not reported

// Returns the number of matches; *ppRanges (process heap, HeapFree it) is
// NULL when there are none
int MdDoc_Find(PMDDOC pdoc, PCWSTR pszQuery, PMDRANGE* ppRanges);


///////////////////////////////////////////////////////////////////////////////
// Rendering context: theme colors, fonts and scale


typedef enum {
   MDC_BG,
   MDC_TEXT,
   MDC_MUTED,
   MDC_HEADING,
   MDC_LINK,
   MDC_BORDER,
   MDC_CODEBG,
   MDC_INLINECODEBG,
   MDC_QUOTEBAR,
   MDC_TABLEALT,
   MDC_ACCENT,
   MDC_ACCENTTEXT,
   MDC_THUMB,
   MDC_SELECTION,
   MDC_SYN_KEYWORD,
   MDC_SYN_STRING,
   MDC_SYN_COMMENT,
   MDC_SYN_NUMBER,
   MDC_SYN_TAG,
   MDC_SYN_ATTR,
   MDC_SYN_META,
   MDC_SYN_ADD,
   MDC_SYN_DEL,
   MDC_FIND,                         // find: every match
   MDC_FINDCURRENT,                  // find: the current match
   MDC_FINDTEXT,                     // find: text over a match
   MDC_COUNT
} MDCOLOR;

#define MDFACE_TEXT     0
#define MDFACE_CODE     1
#define MDFACE_SYMBOL   2

#define MDS_BOLD        0x01
#define MDS_ITALIC      0x02
#define MDS_STRIKE      0x04

#define MD_BASE_EM      15          // body font size in pixels at 100%, 96 DPI
#define MD_MAXFONTS     96

typedef struct {
   HFONT hfont;
   BYTE  bFace, bStyle;
   int   nPx;
   int   nAscent, nDescent, cxSpace;
   int   nCapHeight;                 // height of the capital letters
} MDFONT, *PMDFONT;

typedef struct {
   HDC      hdc;                     // measuring DC
   BOOL     fDeviceDC;               // hdc is the caller's output device (printer)
   HBITMAP  hbmMeasure;              // 32bpp surface: same glyph widths as painting
   HGDIOBJ  hbmMeasureOld;
   double   dScale;                  // zoom * dpi / 96
   int      nEm;                     // body font size in pixels
   BOOL     fDark;
   COLORREF acr[MDC_COUNT];
   WCHAR    szFace[3][LF_FACESIZE];
   WCHAR    szSemibold[LF_FACESIZE];  // device: a real semibold text face
   MDFONT   aFonts[MD_MAXFONTS];
   int      cFonts;
} MDCONTEXT, *PMDCONTEXT;

void MdCtx_Init(PMDCONTEXT pctx);
// Printing: text is measured on the device itself, so the layout matches its
// output exactly; the caller deletes hdcDevice after MdCtx_Destroy
void MdCtx_InitDevice(PMDCONTEXT pctx, HDC hdcDevice);
void MdCtx_Destroy(PMDCONTEXT pctx);
void MdCtx_SetScale(PMDCONTEXT pctx, double dScale);
void MdCtx_SetTheme(PMDCONTEXT pctx, BOOL fDark);
int  MdCtx_Font(PMDCONTEXT pctx, int nFace, int nPx, int nStyle);


///////////////////////////////////////////////////////////////////////////////
// Layout: a flat display list in document coordinates


typedef enum {
   MDI_TEXT,
   MDI_RECT,
   MDI_FRAME,
   MDI_IMAGE,
   MDI_CHECK
} MDITEMTYPE;

typedef struct {
   BYTE   bType;          // MDITEMTYPE
   BYTE   bColor;         // MDCOLOR
   WORD   wFont;          // index into MDCONTEXT.aFonts
   int    x, y, cx, cy;   // bounds
   int    yBase;          // text baseline
   PCWSTR pch;
   int    cch;
   int    iLink;
   int    iExtra;         // MDI_IMAGE: image index; MDI_CHECK: checked
   int    nOrdinal;       // MDI_TEXT: source position of pch[0]
   int    iRun;           //   (-1: not selectable, e.g. list markers)
   int    ich;
} MDITEM, *PMDITEM;

typedef struct {
   int nOrdinal, yTop, yBottom;
} MDEXTENT, *PMDEXTENT;

typedef struct {
   HANDLE    hheap;
   PMDITEM   pItems;    int cItems, cItemsMax;
   int*      pnMaxBottom;           // prefix maximum of item bottoms
   int*      pnMinTop;              // suffix minimum of item tops
   PMDEXTENT pExtents;  int cExtents, cExtentsMax;
   int       cx, cy;
   int       xMin, xMax;            // room around the column it was built for
   BOOL      fWide;                 // a code block is wider than the column:
} MDLAYOUT, *PMDLAYOUT;             //   the layout depends on xMin, xMax

// cx: width of the document column. Code blocks with longer lines may grow
// beyond it, from xMin (<= 0) to xMax (>= cx): the window space around it.
BOOL MdLayout_Build(PMDLAYOUT play, PMDDOC pdoc, PMDCONTEXT pctx, int cx,
   int xMin, int xMax);
void MdLayout_Free(PMDLAYOUT play);
int  MdLayout_HitLink(PMDLAYOUT play, int x, int y);
BOOL MdLayout_IsOverText(PMDLAYOUT play, int x, int y);
BOOL MdLayout_HitPos(PMDLAYOUT play, PMDCONTEXT pctx, int x, int y,
   PMDPOS ppos);
void MdLayout_GetAnchor(PMDLAYOUT play, int y, int* pnOrdinal, int* pnPermille);
int  MdLayout_AnchorY(PMDLAYOUT play, int nOrdinal, int nPermille);
// Bounds of the first line of a range (document coordinates)
BOOL MdLayout_RangeRect(PMDLAYOUT play, PMDCONTEXT pctx, const MDRANGE* pr,
   RECT* prc);


///////////////////////////////////////////////////////////////////////////////
// Painting (pSelStart/pSelEnd may be NULL when nothing is selected; pFind
// holds cFind find matches, iFindCurrent is the current one or -1)


typedef struct {
   const MDRANGE* pFind;
   int            cFind;
   int            iFindCurrent;
} MDHILITE, *PMDHILITE;

void MdPaint(HDC hdc, PMDLAYOUT play, PMDDOC pdoc, PMDCONTEXT pctx,
   int xOrg, int yOrg, int yDocTop, int yDocBottom, int iHoverLink,
   const MDPOS* pSelStart, const MDPOS* pSelEnd, const MDHILITE* phl);


//////////////////////////////// End of File //////////////////////////////////
