# MD Viewer

A simple, elegant and compact viewer for Markdown files on Windows, written in C with the Win32 API.

![MD Viewer showing a Markdown document in a window with three tabs, in the dark theme](docs/screenshot.png)

MD Viewer shows nothing but the documents, in tabs like a web browser: no menus, no toolbar, no scroll bar. A thin scroll thumb and the zoom level appear only while they are needed. It is a single executable, with no installer and no dependencies.

## Download

Download **[MDViewer.exe](https://github.com/Algia71/mdviewer/releases/latest/download/MDViewer.exe)** from the [latest release](https://github.com/Algia71/mdviewer/releases/latest): one file for Windows 10 or later (x64), nothing to build. Then follow [Install](#install).

The program is not digitally signed, so the first time Windows may say *Windows protected your PC*: click **More info › Run anyway**.

## Features

- **Tabs:** every file opens in a tab, in the window used last. Drag a tab to reorder it, pull it out to get a new window, or drop it on the tabs of another window. Right-click a tab for more: duplicate, move to a new window, close the others.
- **Sessions:** when MD Viewer starts again, it reopens the windows and tabs that were open when it was closed, each document where you left it.
- **Markdown:** CommonMark with the GitHub extensions: tables with alignment, task lists, strikethrough and autolinks. Code blocks get syntax coloring, and local images are shown.
- **Light and dark theme:** follows the Windows setting; Ctrl+T switches it.
- **Links:** to headings, to other Markdown files and to web pages. Ctrl+click opens a Markdown file in a new tab, Shift+click in a new window, and the two arrows in the title bar go back and forward.
- **Find:** Ctrl+F opens a small floating find bar with a match counter; every match is highlighted.
- **Selection and copy:** drag, or click two, three or four times for a word, a paragraph or a whole table. Ctrl+C copies formatted text (HTML, with tables and images) that pastes into apps such as Google Docs, plus plain text; Ctrl+Shift+C copies the Markdown source.
- **Print:** the standard print dialog, always in the light theme. Page breaks never cut a line or an image, and the footer shows the file name and the page number.
- **Wide code blocks:** ASCII and box diagrams are never wrapped first. The block grows into the free space of the window, then the font shrinks down to 70%, and only then do lines wrap.
- **Recent files:** the welcome page lists the last 10 files opened. Click one to open it, Ctrl+click to open it in a new tab, Shift+click in a new window.
- **Automatic reload:** an open file reloads by itself when it changes on disk.
- **Big files:** up to 16 MB.
- **Settings:** the window position, zoom and theme are remembered.

## Keys

| Action | Keys |
|:--|:--|
| Open | Ctrl+O, or drop files on the window (on the tabs: all in new tabs) |
| Tabs | Ctrl+N new, Ctrl+W close, Ctrl+Shift+T reopen, Ctrl+Tab next, Ctrl+Shift+Tab previous, Ctrl+1 to Ctrl+8 by position, Ctrl+9 the last |
| Move a tab | Drag it along the others, out into a new window or onto the tabs of another one; Ctrl+Shift+Page Up, Ctrl+Shift+Page Down |
| Window | Ctrl+Shift+N new, Alt+F4 close with all its tabs |
| Scroll | Mouse wheel, ↑, ↓, Page Up, Page Down, Space, Home, End |
| Zoom | Ctrl+mouse wheel, Ctrl++, Ctrl+-, Ctrl+0 |
| Select | Drag, double-click a word, triple-click a paragraph, four clicks a whole table, Shift+click, Ctrl+A |
| Copy | Ctrl+C formatted text and tables, Ctrl+Shift+C Markdown source (the whole document when nothing is selected) |
| Find | Ctrl+F, then Enter or F3 for the next match, Shift+Enter or Shift+F3 for the previous one, Esc to close |
| Print | Ctrl+P |
| Links | Click to follow, Ctrl+click (or middle-click) to open in a new tab, Shift+click in a new window |
| Navigate | The arrows on the left of the title bar; Backspace or Alt+← back, Alt+→ forward |
| Reload | F5 |
| Theme | Ctrl+T switches between light and dark |

Right-click (or Shift+F10) opens a context menu with the main commands. The menu of the window, with the About box, opens with a click on the icon or Alt+Space.

## Install

[Download](#download) `MDViewer.exe` (or [build](#build) it), copy it anywhere and run it once. It registers itself, for the current user only, for **.md**, **.markdown**, **.mdown**, **.mkd** and **.mkdn** files; no administrator rights are needed.

Windows 10 lets only the user choose the default app. If another app still opens .md files, the welcome page explains how to change it: in Explorer, right-click a .md file and choose **Open with › Choose another app**, or use **Settings › Default apps**.

## Uninstall

```bat
MDViewer.exe /unregister
```

Then delete the file. This removes the file association and the settings.

## Requirements

- Windows 10 or later, x64.
- To build: Visual Studio 2022 or later with the *Desktop development with C++* workload and the Windows SDK.

## Build

```bat
build.cmd
```

The script finds Visual C++ by itself (through vswhere), builds the `obj\MdCore.lib` static library and links `bin\MDViewer.exe` (x64, `/W4 /WX`, static runtime).

The load test opens big, long-line, hostile, binary and too-big files, alone and as tabs of one window, and checks load time, memory, responsiveness and a clean exit:

```bat
powershell -ExecutionPolicy Bypass -File tools\LoadTest.ps1
```

## Settings

The settings (window position, zoom, theme, recent files and the last session) are kept in `HKEY_CURRENT_USER\Software\MDViewer`, and the file association in `HKEY_CURRENT_USER\Software\Classes`.

## Project structure

```
build.cmd              build script
src/
  CmnHdr.h             common header, in the style of Jeffrey Richter
  MdCore/              static library: Markdown parser, layout and painting
    MdBlock.c          block parser (CommonMark, GFM tables and task lists)
    MdInline.c         inline parser (emphasis, links, images, autolinks)
    MdDoc.c            document model, links, references, heading anchors
    MdLayout.c         display list for a column width: lines, lists, tables
    MdPaint.c          GDI painting and selection
    MdHilite.c         syntax coloring of code blocks
    MdImage.c          images through WIC
    MdFind.c           find
    MdExport.c         selection and clipboard export (HTML and plain text)
    MdContext.c        color themes and fonts
    MdText.c           memory, strings and encodings
  MDViewer/            the application
    MDViewer.c         program start: one process for all the windows
    Frame.c            window: tabs, title bar, tab keys and menu, theme
    TabStrip.c         layout, animation and painting of the tabs
    TabDrag.c          dragging tabs inside and between windows
    View.c             document view of a tab: keys, mouse, navigation
    Settings.c         settings in the registry, recent files
    Session.c          the windows and tabs that reopen at the next start
    FindBar.c          floating find bar
    Print.c            printing
    About.c            About box
    MdAssoc.c          per-user file association
    DarkMode.c         dark title bar, menus and controls
    Gfx.c              anti-aliased rounded shapes
    Welcome.md         welcome page (embedded as a resource)
    MDViewer.rc        icon, welcome page, manifest and version
samples/
  Sample.md            sample document (the one in the screenshot)
tools/
  LoadTest.ps1         load test
  MakeIcon.ps1         makes the icon
  MdDump.c             prints the parsed block tree of a file
docs/
  screenshot.png       the screenshot above
```

## Author and license

Designed by Alessandro Giancane and written in C by Claude.

© 2026 Alessandro Giancane. Distributed under the MIT License: see the [LICENSE](LICENSE) file.
