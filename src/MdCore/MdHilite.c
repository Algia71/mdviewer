/******************************************************************************
Module:  MdHilite.c
Notices: MD Viewer
Purpose: Lightweight, table-driven syntax coloring for fenced code blocks.
         One generic tokenizer handles comments, strings, numbers, keywords,
         markup tags and diffs; languages differ only by their flags.
******************************************************************************/


#include "MdInt.h"


///////////////////////////////////////////////////////////////////////////////


#define HL_SLASH       0x0001   // // and /* */ comments
#define HL_HASH        0x0002   // # comments
#define HL_DASH        0x0004   // -- comments
#define HL_SEMI        0x0008   // ; comments
#define HL_PREPROC     0x0010   // # at line start is a directive
#define HL_TRIPLE      0x0020   // """ / ''' strings
#define HL_BACKTICK    0x0040   // `template` strings
#define HL_SQUOTE      0x0080   // '...' strings
#define HL_VARS        0x0100   // $variables
#define HL_DECOR       0x0200   // @decorators
#define HL_CI          0x0400   // case-insensitive keywords
#define HL_MARKUP      0x0800   // <tags attr="value">
#define HL_DIFF        0x1000   // +/- lines
#define HL_KEYS        0x2000   // "key": and key: at line start
#define HL_PSBLOCK     0x4000   // <# #> comments
#define HL_REM         0x8000   // REM / :: comments (batch)


static const WCHAR s_szKwC[] =
   L" abstract as async auto await base bool boolean break byte case catch char"
   L" class const constexpr continue crate decimal def default defer delete do"
   L" double dyn else enum explicit export extends extern false final finally"
   L" float fn for foreach friend from fun func function go goto if impl"
   L" implements import in inline instanceof int interface internal is let"
   L" long loop match mod module mut namespace new nil null nullptr object"
   L" operator out override package private protected pub public readonly ref"
   L" register return sealed self short signed sizeof static string struct"
   L" super switch synchronized template this throw throws trait true try"
   L" type typedef typename typeof uint ulong union unsafe unsigned use using"
   L" val var virtual void volatile when where while yield chan select range"
   L" map undefined declare keyof never unknown any number symbol of ";

static const WCHAR s_szKwPy[] =
   L" False None True and as assert async await break class continue def del"
   L" elif else except finally for from global if import in is lambda match"
   L" case nonlocal not or pass raise return self try while with yield print ";

static const WCHAR s_szKwSh[] =
   L" if then else elif fi case esac for while until do done in function"
   L" return local export readonly declare set unset shift exit echo cd"
   L" source alias sudo test true false ";

static const WCHAR s_szKwPs[] =
   L" begin break catch class continue data do dynamicparam else elseif end"
   L" exit filter finally for foreach from function if in param process"
   L" return switch throw trap try until using while true false null ";

static const WCHAR s_szKwSql[] =
   L" select from where and or not insert into values update set delete"
   L" create table drop alter add index primary key foreign references join"
   L" inner left right outer full cross on as group by order having limit"
   L" offset distinct union all null is in exists between like case when"
   L" then else end view database if begin commit rollback transaction int"
   L" integer varchar char text date datetime default unique asc desc count"
   L" sum avg min max with returning true false ";

static const WCHAR s_szKwRb[] =
   L" alias and begin break case class def defined do else elsif end ensure"
   L" false for if in module next nil not or redo rescue retry return self"
   L" super then true undef unless until when while yield require puts ";

static const WCHAR s_szKwLua[] =
   L" and break do else elseif end false for function goto if in local nil"
   L" not or repeat return then true until while ";

static const WCHAR s_szKwBat[] =
   L" echo set if else goto call exit for in do not exist errorlevel"
   L" setlocal endlocal pause shift defined equ neq lss leq gtr geq off on ";

static const WCHAR s_szKwLit[] = L" true false null yes no on off nil ";


typedef struct {
   PCWSTR pszNames;           // space separated, surrounded by spaces
   DWORD  dwFlags;
   PCWSTR pszKeywords;
} LANGDEF;

static const LANGDEF s_aLangs[] = {
   { L" c h cpp c++ cc cxx hpp hxx ino cs csharp c# java js javascript jsx mjs"
     L" cjs ts typescript tsx go golang rust rs swift kotlin kt kts scala php"
     L" dart groovy gradle objc objective-c m mm zig d glsl hlsl cuda proto"
     L" protobuf solidity sol vala ",
     HL_SLASH | HL_PREPROC | HL_SQUOTE | HL_BACKTICK | HL_DECOR, s_szKwC },
   { L" python py py3 python3 gyp bzl starlark ",
     HL_HASH | HL_TRIPLE | HL_SQUOTE | HL_DECOR, s_szKwPy },
   { L" sh bash shell zsh fish ksh console shellsession ",
     HL_HASH | HL_SQUOTE | HL_VARS, s_szKwSh },
   { L" powershell ps ps1 psm1 pwsh ",
     HL_HASH | HL_PSBLOCK | HL_SQUOTE | HL_VARS | HL_CI, s_szKwPs },
   { L" sql mysql pgsql postgres postgresql sqlite tsql plsql ",
     HL_DASH | HL_SLASH | HL_SQUOTE | HL_CI, s_szKwSql },
   { L" ruby rb ", HL_HASH | HL_SQUOTE | HL_VARS, s_szKwRb },
   { L" lua ", HL_DASH | HL_SQUOTE, s_szKwLua },
   { L" json jsonc json5 ", HL_SLASH | HL_KEYS, s_szKwLit },
   { L" yaml yml toml ", HL_HASH | HL_SQUOTE | HL_KEYS, s_szKwLit },
   { L" perl pl r makefile make mk cmake dockerfile docker conf nginx elixir"
     L" ex exs nim coffee tcl ",
     HL_HASH | HL_SQUOTE | HL_VARS, s_szKwLit },
   { L" css scss sass less ", HL_SLASH | HL_SQUOTE, L" " },
   { L" html htm xml xhtml svg xaml xsl xslt plist vue svelte csproj vcxproj"
     L" props targets resx config manifest ",
     HL_MARKUP, L" " },
   { L" diff patch ", HL_DIFF, L" " },
   { L" ini cfg properties editorconfig gitconfig reg ",
     HL_SEMI | HL_HASH | HL_KEYS, s_szKwLit },
   { L" bat cmd batch ", HL_REM | HL_CI | HL_VARS, s_szKwBat },
};


///////////////////////////////////////////////////////////////////////////////


static const LANGDEF* FindLang(PCWSTR pszLang) {

   WCHAR sz[40];
   int cch = lstrlenW(pszLang);
   if (cch == 0 || cch > 36)
      return(NULL);
   sz[0] = L' ';
   CopyMemory(sz + 1, pszLang, cch * sizeof(WCHAR));
   sz[cch + 1] = L' ';
   sz[cch + 2] = 0;
   CharLowerBuffW(sz, cch + 2);
   for (int i = 0; i < chDIMOF(s_aLangs); i++) {
      if (wcsstr(s_aLangs[i].pszNames, sz) != NULL)
         return(&s_aLangs[i]);
   }
   return(NULL);
}


static BOOL IsIdent(WCHAR c) {

   return(Md_IsAsciiAlnum(c) || c == L'_' || (c > 127 && IsCharAlphaW(c)));
}


static BOOL IsKeyword(const LANGDEF* pl, PCWSTR pch, int cch) {

   WCHAR sz[40];
   if (cch > 36)
      return(FALSE);
   sz[0] = L' ';
   CopyMemory(sz + 1, pch, cch * sizeof(WCHAR));
   sz[cch + 1] = L' ';
   sz[cch + 2] = 0;
   if (pl->dwFlags & HL_CI)
      CharLowerBuffW(sz, cch + 2);
   return(wcsstr(pl->pszKeywords, sz) != NULL);
}


static BOOL At(PCWSTR p, int n, int i, PCWSTR pszSeq) {

   int c = lstrlenW(pszSeq);
   return(i + c <= n && wcsncmp(p + i, pszSeq, c) == 0);
}


static int ToEol(PCWSTR p, int n, int i) {

   while (i < n && p[i] != L'\n')
      i++;
   return(i);
}


static int FindEnd(PCWSTR p, int n, int i, PCWSTR pszSeq) {

   int c = lstrlenW(pszSeq);
   for (; i + c <= n; i++) {
      if (wcsncmp(p + i, pszSeq, c) == 0)
         return(i + c);
   }
   return(n);
}


static void Fill(PBYTE pb, int iFrom, int iTo, BYTE bColor) {

   for (int i = iFrom; i < iTo; i++)
      pb[i] = bColor;
}


///////////////////////////////////////////////////////////////////////////////


static void HighlightMarkup(PCWSTR p, int n, PBYTE pb) {

   for (int i = 0; i < n; ) {
      if (At(p, n, i, L"<!--")) {
         int e = FindEnd(p, n, i + 4, L"-->");
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
      } else if (p[i] == L'<' && i + 1 < n &&
         (Md_IsAsciiAlpha(p[i + 1]) || Md_InSet(p[i + 1], L"/!?"))) {
         int j = i + 1;
         while (j < n && Md_InSet(p[j], L"/!?"))
            j++;
         while (j < n && (IsIdent(p[j]) || Md_InSet(p[j], L":-.")))
            j++;
         Fill(pb, i + 1, j, MDC_SYN_TAG);
         // attributes up to '>'
         while (j < n && p[j] != L'>') {
            if (p[j] == L'"' || p[j] == L'\'') {
               WCHAR q = p[j];
               int k = j + 1;
               while (k < n && p[k] != q)
                  k++;
               k = chMIN(k + 1, n);
               Fill(pb, j, k, MDC_SYN_STRING);
               j = k;
            } else if (IsIdent(p[j])) {
               int k = j;
               while (k < n && (IsIdent(p[k]) || Md_InSet(p[k], L":-.")))
                  k++;
               Fill(pb, j, k, MDC_SYN_ATTR);
               j = k;
            } else {
               j++;
            }
         }
         i = chMIN(j + 1, n);
      } else if (p[i] == L'&') {
         int j = i + 1;
         while (j < n && j - i < 10 && (Md_IsAsciiAlnum(p[j]) || p[j] == L'#'))
            j++;
         if (j < n && p[j] == L';') {
            Fill(pb, i, j + 1, MDC_SYN_META);
            i = j + 1;
         } else {
            i++;
         }
      } else {
         i++;
      }
   }
}


static void HighlightDiff(PCWSTR p, int n, PBYTE pb) {

   for (int i = 0; i < n; ) {
      int e = ToEol(p, n, i);
      BYTE b = MDC_TEXT;
      if (At(p, n, i, L"+++") || At(p, n, i, L"---") || At(p, n, i, L"@@") ||
         At(p, n, i, L"diff ") || At(p, n, i, L"index "))
         b = MDC_SYN_META;
      else if (p[i] == L'+')
         b = MDC_SYN_ADD;
      else if (p[i] == L'-')
         b = MDC_SYN_DEL;
      Fill(pb, i, e, b);
      i = e + 1;
   }
}


static void HighlightCode(const LANGDEF* pl, PCWSTR p, int n, PBYTE pb) {

   DWORD f = pl->dwFlags;
   BOOL fLineStart = TRUE;

   for (int i = 0; i < n; ) {
      WCHAR c = p[i];

      if (c == L'\n') {
         fLineStart = TRUE;
         i++;
         continue;
      }
      if (c == L' ') {
         i++;
         continue;
      }

      BOOL fAtLineStart = fLineStart;
      fLineStart = FALSE;
      BOOL fPrevSpace = (i == 0 || p[i - 1] == L' ' || p[i - 1] == L'\n' ||
         p[i - 1] == L'\t');

      // Comments
      if ((f & HL_SLASH) && At(p, n, i, L"//")) {
         int e = ToEol(p, n, i);
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }
      if ((f & HL_SLASH) && At(p, n, i, L"/*")) {
         int e = FindEnd(p, n, i + 2, L"*/");
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }
      if ((f & HL_PSBLOCK) && At(p, n, i, L"<#")) {
         int e = FindEnd(p, n, i + 2, L"#>");
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }
      if ((f & HL_PREPROC) && c == L'#' && fAtLineStart) {
         int e = ToEol(p, n, i);
         Fill(pb, i, e, MDC_SYN_META);
         i = e;
         continue;
      }
      if ((f & HL_HASH) && c == L'#' && fPrevSpace) {
         int e = ToEol(p, n, i);
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }
      if ((f & HL_DASH) && At(p, n, i, L"--")) {
         int e = ToEol(p, n, i);
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }
      if ((f & HL_SEMI) && c == L';' && fAtLineStart) {
         int e = ToEol(p, n, i);
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }
      if ((f & HL_REM) && fAtLineStart && (At(p, n, i, L"::") ||
         ((n - i >= 4) && CompareStringOrdinal(p + i, 4, L"rem ", 4, TRUE) ==
            CSTR_EQUAL))) {
         int e = ToEol(p, n, i);
         Fill(pb, i, e, MDC_SYN_COMMENT);
         i = e;
         continue;
      }

      // Strings
      if ((f & HL_TRIPLE) && (At(p, n, i, L"\"\"\"") || At(p, n, i, L"'''"))) {
         WCHAR sz[4] = { c, c, c, 0 };
         int e = FindEnd(p, n, i + 3, sz);
         Fill(pb, i, e, MDC_SYN_STRING);
         i = e;
         continue;
      }
      if (c == L'"' || ((f & HL_SQUOTE) && c == L'\'') ||
         ((f & HL_BACKTICK) && c == L'`')) {
         int j = i + 1;
         while (j < n && p[j] != c && (p[j] != L'\n' || c == L'`')) {
            if (p[j] == L'\\' && j + 1 < n)
               j++;
            j++;
         }
         int e = (j < n && p[j] == c) ? j + 1 : j;
         int k = e;
         while (k < n && p[k] == L' ')
            k++;
         BOOL fKey = (f & HL_KEYS) && k < n && p[k] == L':';
         Fill(pb, i, e, (BYTE) (fKey ? MDC_SYN_ATTR : MDC_SYN_STRING));
         i = e;
         continue;
      }

      // Variables and decorators
      if ((f & HL_VARS) && (c == L'$' || (c == L'%' && (f & HL_REM)))) {
         int j = i + 1;
         if (j < n && p[j] == L'{') {
            while (j < n && p[j] != L'}' && p[j] != L'\n')
               j++;
            j = chMIN(j + 1, n);
         } else {
            while (j < n && (IsIdent(p[j]) || p[j] == L':'))
               j++;
            if (c == L'%' && j < n && p[j] == L'%')
               j++;
         }
         Fill(pb, i, j, MDC_SYN_ATTR);
         i = chMAX(j, i + 1);
         continue;
      }
      if ((f & HL_DECOR) && c == L'@' && i + 1 < n && IsIdent(p[i + 1])) {
         int j = i + 1;
         while (j < n && (IsIdent(p[j]) || p[j] == L'.'))
            j++;
         Fill(pb, i, j, MDC_SYN_META);
         i = j;
         continue;
      }

      // Numbers
      if (chINRANGE(L'0', c, L'9') && (i == 0 || !IsIdent(p[i - 1]))) {
         int j = i + 1;
         while (j < n && (IsIdent(p[j]) || (p[j] == L'.' && j + 1 < n &&
            chINRANGE(L'0', p[j + 1], L'9'))))
            j++;
         Fill(pb, i, j, MDC_SYN_NUMBER);
         i = j;
         continue;
      }

      // Identifiers and keywords
      if (IsIdent(c) || ((f & HL_PREPROC) == 0 && c == L'-' && (f & HL_CI))) {
         int j = i + 1;
         while (j < n && (IsIdent(p[j]) || ((f & HL_CI) && p[j] == L'-')))
            j++;
         if ((f & HL_KEYS) && fAtLineStart) {
            int k = j;
            while (k < n && p[k] == L' ')
               k++;
            if (k < n && (p[k] == L':' || p[k] == L'=')) {
               Fill(pb, i, j, MDC_SYN_ATTR);
               i = j;
               continue;
            }
         }
         if (IsKeyword(pl, p + i, j - i))
            Fill(pb, i, j, MDC_SYN_KEYWORD);
         i = j;
         continue;
      }
      i++;
   }
}


///////////////////////////////////////////////////////////////////////////////


void Md_Highlight(PMDDOC pdoc, PMDBLOCK pb) {

   if (pb->pszLang == NULL || pb->pszText == NULL || pb->cchText == 0)
      return;
   const LANGDEF* pl = FindLang(pb->pszLang);
   if (pl == NULL)
      return;

   pb->pbColors = (PBYTE) Md_Alloc(pdoc->hheap, pb->cchText);
   FillMemory(pb->pbColors, pb->cchText, MDC_TEXT);
   if (pl->dwFlags & HL_MARKUP)
      HighlightMarkup(pb->pszText, pb->cchText, pb->pbColors);
   else if (pl->dwFlags & HL_DIFF)
      HighlightDiff(pb->pszText, pb->cchText, pb->pbColors);
   else
      HighlightCode(pl, pb->pszText, pb->cchText, pb->pbColors);
}


//////////////////////////////// End of File //////////////////////////////////
