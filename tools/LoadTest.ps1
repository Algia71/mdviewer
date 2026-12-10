<#
  LoadTest.ps1 - MD Viewer load test

  Generates large and hostile Markdown files, opens each one in MD Viewer and
  checks that the viewer survives: load time, peak memory, responsiveness
  (also after jumping to the end of the document) and a clean exit. Files
  above the size limit (16 MB) must show the "file is too big" page, and
  binary files the "not a text file" page. The last case opens several of
  them as tabs of one window and shows each tab.
  A screenshot of every case is saved next to the generated files.

  powershell -ExecutionPolicy Bypass -File tools\LoadTest.ps1
     [-Exe bin\MDViewer.exe] [-OutDir %TEMP%\MDViewerLoadTest]
     [-SizesMB 1,8,15] [-TimeoutSec 180] [-Keep]

  The test drives the viewer with window messages only (no real keyboard or
  mouse input), so it can run while you use the PC; /separate keeps it out
  of the MD Viewer windows already open. It saves and restores the text on
  the clipboard (the checks of the error pages copy the page), the recent
  files and the window position.
#>
param(
   [string] $Exe = (Join-Path $PSScriptRoot '..\bin\MDViewer.exe'),
   [string] $OutDir = (Join-Path $env:TEMP 'MDViewerLoadTest'),
   [int[]]  $SizesMB = @(1, 8, 15),
   [int]    $TimeoutSec = 180,
   [switch] $Keep
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class LT {
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint f, uint ms, out IntPtr r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool DeviceIoControl(IntPtr h, uint code, IntPtr i, uint ci, IntPtr o, uint co, out uint r, IntPtr ov);
  public static bool Responds(IntPtr h, uint ms) { IntPtr r; return SendMessageTimeout(h, 0, IntPtr.Zero, IntPtr.Zero, 2, ms, out r) != IntPtr.Zero; }
  public static bool SetSparse(Microsoft.Win32.SafeHandles.SafeFileHandle f) { uint r; return DeviceIoControl(f.DangerousGetHandle(), 0x900C4, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero); }
}
"@

$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Force $OutDir | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding($false)


###############################################################################
# Test files


# Realistic Markdown: headings, emphasis, links, lists, tables, code, quotes
function New-MixedFile([string] $Path, [long] $Bytes) {
   $w = New-Object System.IO.StreamWriter($Path, $false, $utf8, 1MB)
   $w.WriteLine('# Load test document'); $w.WriteLine()
   $n = 0
   while ($w.BaseStream.Length -lt $Bytes) {
      $n++
      $w.Write(@"
## Section $n

Paragraph $n with **bold**, *italic*, ~~struck~~ and ``inline code``, a [link](https://example.com/page/$n) and enough ordinary words to wrap across the column, so the layout has real work to do on every line of this test document.

- First item of list $n with ``code``
- Second item
  - Nested item $n
  - [x] Done task
1. One
2. Two

| Name | Value | Notes |
|:--|--:|:--|
| alpha | $n | first row |
| beta | $(2 * $n) | second row |

``````c
int Function$n(int x) {
   return x * $n;   // a comment
}
``````

> Quote ${n}: some *emphasis* here and **strong** there.

---


"@)
      if ($n % 256 -eq 0) { $w.Flush() }
   }
   $w.Close()
}


# One paragraph made of a single, very long line
function New-LongLineFile([string] $Path, [long] $Bytes) {
   $w = New-Object System.IO.StreamWriter($Path, $false, $utf8, 1MB)
   $chunk = ('lorem ipsum dolor sit amet **bold** *italic* `code` ' * 64)
   while ($w.BaseStream.Length -lt $Bytes) { $w.Write($chunk); $w.Flush() }
   $w.WriteLine()
   $w.Close()
}


# One word with no blanks at all (base64 blobs, minified data)
function New-LongWordFile([string] $Path, [long] $Bytes) {
   $w = New-Object System.IO.StreamWriter($Path, $false, $utf8, 1MB)
   $chunk = ('Lorem0ipsum1dolor2sit3amet4consectetur5adipiscing6elit7' * 64)
   while ($w.BaseStream.Length -lt $Bytes) { $w.Write($chunk); $w.Flush() }
   $w.WriteLine()
   $w.Close()
}


# Tens of thousands of equal headings (anchors "notes", "notes-1"...),
# reference definitions and reference links
function New-ManyRefsFile([string] $Path, [int] $Count) {
   $w = New-Object System.IO.StreamWriter($Path, $false, $utf8, 1MB)
   for ($i = 0; $i -lt $Count; $i++) {
      $w.WriteLine("## Notes"); $w.WriteLine()
      $w.WriteLine("See [item $i][ref $i] and [the first one][REF 0]."); $w.WriteLine()
      $w.WriteLine("[ref $i]: https://example.com/items/$i"); $w.WriteLine()
   }
   $w.Close()
}


# Hostile syntax: deep nesting, unclosed brackets and emphasis runs
function New-HostileFile([string] $Path) {
   $w = New-Object System.IO.StreamWriter($Path, $false, $utf8, 1MB)
   $w.WriteLine('# Hostile input'); $w.WriteLine()
   $w.WriteLine(('>' * 20000) + ' quote nested 20000 times'); $w.WriteLine()
   for ($i = 0; $i -lt 2000; $i++) { $w.WriteLine((' ' * (2 * $i)) + "- level $i") }
   $w.WriteLine()
   $w.WriteLine('[' * 200000); $w.WriteLine()
   $w.WriteLine('*a' * 200000); $w.WriteLine()
   $w.WriteLine('_' * 200000 + 'x'); $w.WriteLine()
   $w.WriteLine('`' * 100000 + 'x' + '``' * 50000); $w.WriteLine()
   $w.WriteLine('<' * 100000); $w.WriteLine()
   $w.WriteLine('| a ' * 5000 + '|'); $w.WriteLine('|--' * 5000 + '|'); $w.WriteLine('| b ' * 5000 + '|')
   $w.WriteLine()
   $w.WriteLine('![' * 50000 + '](x)' * 50000)
   $w.Close()
}


# Random bytes with a .md extension
function New-BinaryFile([string] $Path, [long] $Bytes) {
   $rng = New-Object System.Random 1234
   $buf = New-Object byte[] (1MB)
   $fs = [System.IO.File]::Create($Path)
   for ($i = 0; $i -lt [math]::Ceiling($Bytes / 1MB); $i++) { $rng.NextBytes($buf); $fs.Write($buf, 0, $buf.Length) }
   $fs.Close()
}


# A sparse file far beyond the limit (no disk space used); $false if the
# file system cannot make it
function New-SparseFile([string] $Path, [long] $Bytes) {
   $fs = [System.IO.File]::Create($Path)
   try {
      if (-not [LT]::SetSparse($fs.SafeFileHandle)) { return $false }
      $fs.SetLength($Bytes)
      return $true
   } finally { $fs.Close() }
}


###############################################################################
# Running a case


function Save-Shot([IntPtr] $h, [string] $Path) {
   $r = New-Object LT+RECT
   [LT]::GetWindowRect($h, [ref] $r) | Out-Null
   $bmp = New-Object System.Drawing.Bitmap(($r.R - $r.L), ($r.B - $r.T))
   $g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc()
   [LT]::PrintWindow($h, $hdc, 2) | Out-Null
   $g.ReleaseHdc($hdc); $g.Dispose(); $bmp.Save($Path); $bmp.Dispose()
}


# Waits until the window answers messages; seconds waited, or -1 on timeout
function Wait-Responsive([System.Diagnostics.Process] $p, [IntPtr] $h, [System.Diagnostics.Stopwatch] $sw) {
   while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
      if ($p.HasExited) { return -2 }
      if ([LT]::Responds($h, 250)) { return $sw.Elapsed.TotalSeconds }
      Start-Sleep -Milliseconds 100
   }
   return -1
}


# $Expect: a regular expression the page must contain (error pages), or ''.
# More than one path: one tab each, all shown in turn.
function Invoke-Case([string] $Name, [string[]] $Path, [string] $Expect) {
   $size = ($Path | ForEach-Object { (Get-Item $_).Length } | Measure-Object -Sum).Sum
   $res = [ordered] @{
      Case = $Name; SizeMB = [math]::Round($size / 1MB, 1); LoadSec = $null
      EndSec = $null; PeakMB = $null; Exit = $null; Result = 'FAIL'
   }
   $sw = [System.Diagnostics.Stopwatch]::StartNew()
   $list = ($Path | ForEach-Object { "`"$_`"" }) -join ' '
   $p = Start-Process $Exe -ArgumentList "/separate $list" -PassThru
   $h = [IntPtr]::Zero
   while ($h -eq [IntPtr]::Zero -and -not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
      Start-Sleep -Milliseconds 100; $p.Refresh(); $h = $p.MainWindowHandle
   }
   if ($p.HasExited) { $res.Exit = $p.ExitCode; $res.Result = 'CRASH (no window)'; return [pscustomobject] $res }
   if ($h -eq [IntPtr]::Zero) { $res.Result = 'HUNG (no window)'; $p.Kill(); return [pscustomobject] $res }

   [LT]::SetWindowPos($h, [IntPtr]::Zero, 40, 20, 900, 680, 0x4014) | Out-Null   # async: never blocks on a busy viewer
   $t = Wait-Responsive $p $h $sw
   if ($t -lt 0) {
      $res.Result = if ($t -eq -2) { "CRASH (exit $($p.ExitCode))" } else { 'HUNG' }
      if (-not $p.HasExited) { $p.Kill() }
      return [pscustomobject] $res
   }
   # The other tabs: their files load when they are shown
   for ($i = 0; $i -lt $Path.Count -and $Path.Count -gt 1; $i++) {
      [LT]::PostMessage($h, 0x111, [IntPtr] (411 + $i), [IntPtr]::Zero) | Out-Null   # Ctrl+1...
      Start-Sleep -Milliseconds 200
      $t = Wait-Responsive $p $h $sw
      if ($t -lt 0) {
         $res.Result = if ($t -eq -2) { "CRASH at tab $($i + 1) (exit $($p.ExitCode))" } else { "HUNG at tab $($i + 1)" }
         if (-not $p.HasExited) { $p.Kill() }
         return [pscustomobject] $res
      }
   }
   $res.LoadSec = [math]::Round($t, 1)
   Start-Sleep -Milliseconds 500
   Save-Shot $h (Join-Path $OutDir "$Name-top.png")

   # The end of the document: lays out and paints the last page
   $sw2 = [System.Diagnostics.Stopwatch]::StartNew()
   [LT]::PostMessage($h, 0x100, [IntPtr] 0x23, [IntPtr] 0x01000001) | Out-Null   # VK_END
   Start-Sleep -Milliseconds 800
   $t = Wait-Responsive $p $h $sw2
   if ($t -lt 0) {
      $res.Result = if ($t -eq -2) { "CRASH at end (exit $($p.ExitCode))" } else { 'HUNG at end' }
      if (-not $p.HasExited) { $p.Kill() }
      return [pscustomobject] $res
   }
   $res.EndSec = [math]::Round($t, 1)
   Save-Shot $h (Join-Path $OutDir "$Name-end.png")

   # Files over the limit and binary files: the page must say so (copied
   # with the context menu's Copy command, which copies the whole page)
   $ok = $true
   if ($Expect) {
      Set-Clipboard -Value '-'
      [LT]::PostMessage($h, 0x111, [IntPtr] 202, [IntPtr]::Zero) | Out-Null   # IDM_CTX_COPY
      Start-Sleep -Milliseconds 600
      $text = [string] (Get-Clipboard -Raw)
      $ok = $text -match $Expect
      if (-not $ok) { $res.Result = "FAIL (no `"$Expect`" page)" }
   }

   $p.Refresh()
   $res.PeakMB = [math]::Round($p.PeakWorkingSet64 / 1MB)
   $p.CloseMainWindow() | Out-Null
   if (-not $p.WaitForExit(15000)) { $p.Kill(); $res.Result = 'HUNG on close'; return [pscustomobject] $res }
   $res.Exit = $p.ExitCode
   if ($ok) { $res.Result = if ($p.ExitCode -eq 0) { 'OK' } else { "EXIT $($p.ExitCode)" } }
   return [pscustomobject] $res
}


###############################################################################
# Main


$clip = Get-Clipboard -Raw
$reg = 'HKCU:\Software\MDViewer'
$settings = Get-ItemProperty $reg -ErrorAction SilentlyContinue
$exit = 1
$cases = @()
try {
   Write-Host "Generating test files in $OutDir ..."
   foreach ($mb in $SizesMB) {
      $f = Join-Path $OutDir "mixed-$($mb)MB.md"
      if (-not (Test-Path $f)) { New-MixedFile $f ([long] $mb * 1MB - 4KB) }
      $cases += ,@("mixed-$($mb)MB", $f, '')
   }
   $f = Join-Path $OutDir 'longline-8MB.md'
   if (-not (Test-Path $f)) { New-LongLineFile $f 8MB }
   $cases += ,@('longline-8MB', $f, '')
   $f = Join-Path $OutDir 'longword-8MB.md'
   if (-not (Test-Path $f)) { New-LongWordFile $f 8MB }
   $cases += ,@('longword-8MB', $f, '')
   $f = Join-Path $OutDir 'manyrefs.md'
   if (-not (Test-Path $f)) { New-ManyRefsFile $f 50000 }
   $cases += ,@('manyrefs', $f, '')
   $f = Join-Path $OutDir 'hostile.md'
   if (-not (Test-Path $f)) { New-HostileFile $f }
   $cases += ,@('hostile', $f, '')
   $f = Join-Path $OutDir 'binary-8MB.md'
   if (-not (Test-Path $f)) { New-BinaryFile $f 8MB }
   $cases += ,@('binary-8MB', $f, 'not a text file')
   $f = Join-Path $OutDir 'toobig-17MB.md'
   if (-not (Test-Path $f)) { New-MixedFile $f (17MB) }
   $cases += ,@('toobig-17MB', $f, 'too big')
   $f = Join-Path $OutDir 'toobig-5GB-sparse.md'
   if ((Test-Path $f) -or (New-SparseFile $f 5GB)) { $cases += ,@('toobig-5GB', $f, 'too big') }
   else { Write-Host 'Sparse files not supported here: 5 GB case skipped' }

   $tabs = $cases | Where-Object { $_[0] -in "mixed-$($SizesMB[0])MB", 'longword-8MB', 'manyrefs', 'hostile', 'binary-8MB', 'toobig-17MB' } |
      ForEach-Object { $_[1] }
   $cases += ,@('tabs', $tabs, '')

   $results = foreach ($c in $cases) {
      Write-Host "Running $($c[0]) ..."
      Invoke-Case $c[0] $c[1] $c[2]
   }
   $results | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
   $results | Export-Csv (Join-Path $OutDir 'results.csv') -NoTypeInformation
   Write-Host "Screenshots and results.csv in $OutDir"
   if (@($results | Where-Object { $_.Result -ne 'OK' }).Count -gt 0) { $exit = 1 } else { $exit = 0 }
} finally {
   if ($clip) { Set-Clipboard -Value $clip }
   if ($settings -and $settings.Recent) { Set-ItemProperty $reg Recent ([string[]] $settings.Recent) -Type MultiString }
   elseif ($settings) { Remove-ItemProperty $reg Recent -ErrorAction SilentlyContinue }
   if ($settings -and $settings.Placement) { Set-ItemProperty $reg Placement ([byte[]] $settings.Placement) -Type Binary }
   if (-not $Keep) { Get-ChildItem $OutDir -Filter *.md | Remove-Item -Force }
}
exit $exit
