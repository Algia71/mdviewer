# Project Overview
MD file visualizer: a simple, elegant, and compact viewer for MD files

# Tech Stack
- **Stack:** C, Windows SDK, Jeffrey Richter style, static libraries

# Commands
- **Build:** `build.cmd` (finds Visual Studio via vswhere; /W4 /WX) → `obj\MdCore.lib` + `bin\MDViewer.exe`
- **Install:** simply copy the file and run manually the first time (registers HKCU association; Windows 10 lets only the user pick the default app, so if another app owns .md the welcome page shows how: Explorer "Open with › Choose another app" or Settings › Default apps)
- **Uninstall:** `MDViewer.exe /unregister`, then delete the file
- **Run:** it will run whenever I double click a .MD file on Windows Explorer
- **Load test:** `powershell -ExecutionPolicy Bypass -File tools\LoadTest.ps1 [-Keep]` opens big (up to the limit), long-line, long-word, many-references, hostile, binary and too-big files; checks load time, memory, responsiveness and clean exit (results.csv and screenshots in %TEMP%\MDViewerLoadTest)
- **MD file navigation:**: Mouse Wheel, cursor buttons, page up page down (no panning with the left mouse button)
- **Zoom:** Ctrl+Mouse Wheel, Ctrl++ / Ctrl+- / Ctrl+0 (no Shift+wheel)
- **Close:** Alt+F4 only (no Esc, no Ctrl+W); Esc only hides the find bar or clears the selection
- **Find:** Ctrl+F opens a small floating find bar (top right: query, match counter, previous/next, close), like Claude for Windows; Enter/F3 next, Shift+Enter/Shift+F3 previous, Esc hides it; matches highlighted, current one in orange
- **Print:** Ctrl+P or the context menu item "Print..." ("Stampa..."): standard print dialog (printer, pages, copies), always light theme, 10.5 pt text measured on the printer, 20 mm margins, page breaks never cut a line/image and keep headings with what follows, footer with file name and "n / N"
- **Selection & copy:** left mouse drag selects text (double-click word, triple-click paragraph or table cell, four clicks the whole table when inside one, otherwise the paragraph; Ctrl+A all); Ctrl+C copies formatted (HTML, tables included) + plain text (tables tab-separated); images go into the HTML as data: URLs so they paste into web apps too (PNG/JPEG/GIF files as they are, other formats and the welcome icon as PNG, with the document's width/height; up to 32 MB of images per copy, then file links; web images keep their address); Ctrl+Shift+C copies the Markdown source of the selection; with nothing selected both copy the whole document (Ctrl+Shift+C: the whole file), like the context menu

# Other specs
- **UI:** no menus, no toolbar, nothing except the MD file displayed
- **Context menu:** right-click (or Shift+F10 / menu key), shortcuts always shown: Select All (Ctrl+A) | separator | Copy (Ctrl+C), Copy Markdown (Ctrl+Shift+C), Find... (Ctrl+F), Print... (Ctrl+P), Reload (F5) | separator | Zoom › [Increase (Ctrl++), Decrease (Ctrl+-), separator, Reset (Ctrl+0)], Switch Dark Mode (Ctrl+T). Italian UI: Seleziona tutto, Copia, Copia Markdown, Trova..., Stampa..., Ricarica, Zoom › [Aumenta, Riduci, Ripristina], Attiva/disattiva modalità scura. The copy items work on the selection, or on the whole document when nothing is selected (Copy Markdown then copies the whole file); Increase/Decrease are grayed at the zoom limits
- **System menu:** only the standard items plus "About..." ("Informazioni su..."); no Print
- **Big files:** up to 16 MB (about 4 s and 700 MB); larger files show a "This file is too big" page (size and limit), binary files (NUL bytes in the first 64 KB) a "This is not a text file" page; for files over 1 MB the window appears before loading
- **Wide code blocks:** lines longer than the column (ASCII/box diagrams) are never wrapped first: the block grows into the window's free space (right, then left), then the font shrinks down to 70%, and only then lines wrap; box-drawing blocks use the font's cell height so vertical lines join
- **Welcome page:** the program icon left of the "MD Viewer" title, centered on the capitals (`<img src="mdviewer:icon" width="40" height="40" align="middle">`; MdCore honors `<img>` width/height and align="middle")
- **Recent files:** the last 10 files opened (HKCU\Software\MDViewer, REG_MULTI_SZ "Recent", most recent first; reloads keep the order; `/unregister` deletes it with the other settings) appear on the welcome page in a "Recent files" section before Keys: file name as a link, then the folder, then "Ctrl+click a file to open it in a new window."; the whole section is hidden when the list is empty. Click opens the file in this window (Back returns), Ctrl+click opens it in a new window; a file that no longer exists asks (task dialog "This file no longer exists", Remove / Keep; Italian "Questo file non esiste più", Rimuovi / Mantieni) whether to drop it from the list
- **About box:** only entry point is the system menu item "Informazioni su..." ("About..." in English), styled like nnotepad's About box, text in English, following the viewer's light/dark theme; the copyright line reads "© 2026 Alessandro Giancane. MIT License.", the same statement as nnotepad's About box (LICENSE file at the repo root); the name "Alessandro Giancane" there is a link to the GitHub repo https://github.com/Algia71/mdviewer (link color, underlined and hand cursor under the mouse, opens the default browser)

# Rules for Claude
- I give you large autonomy; but I want to validate the UI layout before coding ends
- No intros, no outtros, no questions to me except critical/blocking ones
