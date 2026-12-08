# MakeIcon.ps1 - MD Viewer
# Draws the application icon (rounded blue square with the Markdown mark)
# at every standard size and writes a PNG-compressed .ico file.
#
#   powershell -ExecutionPolicy Bypass -File tools\MakeIcon.ps1 src\MDViewer\MDViewer.ico

param([Parameter(Mandatory = $true)][string]$OutFile)

Add-Type -AssemblyName System.Drawing

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256

# Markdown mark polygons in a 208 x 128 box; the marks span x 30..185, y 30..98
$m = @(@(30,98),@(30,30),@(50,30),@(70,55),@(90,30),@(110,30),@(110,98),
       @(90,98),@(90,59),@(70,84),@(50,59),@(50,98))
$arrow = @(@(155,98),@(125,65),@(145,65),@(145,30),@(165,30),@(165,65),@(185,65))

function New-Points($poly, [double]$scale, [double]$dx, [double]$dy) {
   $pts = New-Object 'System.Drawing.PointF[]' $poly.Count
   for ($i = 0; $i -lt $poly.Count; $i++) {
      $pts[$i] = New-Object System.Drawing.PointF(
         [single]($poly[$i][0] * $scale + $dx), [single]($poly[$i][1] * $scale + $dy))
   }
   return ,$pts
}

$images = @()
foreach ($s in $sizes) {
   $bmp = New-Object System.Drawing.Bitmap($s, $s,
      [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
   $g = [System.Drawing.Graphics]::FromImage($bmp)
   $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
   $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
   $g.Clear([System.Drawing.Color]::Transparent)

   # Rounded square
   $inset = [Math]::Max(0.5, $s * 0.03)
   $w = $s - 2 * $inset
   $r = $w * 0.22
   $path = New-Object System.Drawing.Drawing2D.GraphicsPath
   $path.AddArc($inset, $inset, 2 * $r, 2 * $r, 180, 90)
   $path.AddArc($inset + $w - 2 * $r, $inset, 2 * $r, 2 * $r, 270, 90)
   $path.AddArc($inset + $w - 2 * $r, $inset + $w - 2 * $r, 2 * $r, 2 * $r, 0, 90)
   $path.AddArc($inset, $inset + $w - 2 * $r, 2 * $r, 2 * $r, 90, 90)
   $path.CloseFigure()
   $rect = New-Object System.Drawing.RectangleF($inset, $inset, $w, $w)
   $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush($rect,
      [System.Drawing.Color]::FromArgb(255, 0x3B, 0x82, 0xF6),
      [System.Drawing.Color]::FromArgb(255, 0x1D, 0x4E, 0xD8), 90.0)
   $g.FillPath($brush, $path)

   # Markdown mark, centered
   $scale = ($s * 0.70) / 155.0
   $dx = ($s - 155.0 * $scale) / 2 - 30 * $scale
   $dy = ($s - 68.0 * $scale) / 2 - 30 * $scale
   $white = [System.Drawing.Brushes]::White
   $g.FillPolygon($white, (New-Points $m $scale $dx $dy))
   $g.FillPolygon($white, (New-Points $arrow $scale $dx $dy))

   $g.Dispose()
   $ms = New-Object System.IO.MemoryStream
   $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
   $bmp.Dispose()
   $images += ,@($s, $ms.ToArray())
}

# ICONDIR + ICONDIRENTRY[] + PNG images
$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($out)
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($img in $images) {
   $s = $img[0]; $data = $img[1]
   $b = if ($s -ge 256) { 0 } else { $s }
   $bw.Write([Byte]$b); $bw.Write([Byte]$b); $bw.Write([Byte]0); $bw.Write([Byte]0)
   $bw.Write([UInt16]1); $bw.Write([UInt16]32)
   $bw.Write([UInt32]$data.Length); $bw.Write([UInt32]$offset)
   $offset += $data.Length
}
foreach ($img in $images) { $bw.Write([byte[]]$img[1]) }
$bw.Flush()
[System.IO.File]::WriteAllBytes($OutFile, $out.ToArray())
Write-Output "Wrote $OutFile ($($out.Length) bytes)"
