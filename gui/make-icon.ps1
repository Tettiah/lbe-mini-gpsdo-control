# Draws the app icon and writes lbe-mini-gpsdo-control.ico (PNG images at several sizes) next to this script.
# Original artwork: a square wave on a blue tile with a satellite signal. No vendor logo or branding.
# usage: powershell -ExecutionPolicy Bypass -File make-icon.ps1 [preview.png]
param([string]$Preview)

Add-Type -AssemblyName System.Drawing

function New-IconImage([int]$s) {
    $bmp = New-Object System.Drawing.Bitmap($s, $s, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.ScaleTransform($s / 256.0, $s / 256.0)

    # rounded blue tile
    $tile = New-Object System.Drawing.Drawing2D.GraphicsPath
    $r = 56
    $tile.AddArc(4, 4, $r * 2, $r * 2, 180, 90)
    $tile.AddArc(252 - $r * 2, 4, $r * 2, $r * 2, 270, 90)
    $tile.AddArc(252 - $r * 2, 252 - $r * 2, $r * 2, $r * 2, 0, 90)
    $tile.AddArc(4, 252 - $r * 2, $r * 2, $r * 2, 90, 90)
    $tile.CloseFigure()
    $g.FillPath((New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(24, 62, 120))), $tile)

    # square-wave output, the thing the device produces: a frequency reference, not a time display
    $pen = New-Object System.Drawing.Pen([System.Drawing.Color]::White, 20)
    $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $pen.StartCap = $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pts = @(@(30,206), @(30,128), @(78,128), @(78,206), @(128,206), @(128,128), @(178,128), @(178,206), @(224,206))
    $g.DrawLines($pen, [System.Drawing.PointF[]]($pts | ForEach-Object { New-Object System.Drawing.PointF($_[0], $_[1]) }))

    # signal arcs and satellite dot, upper right
    $green = [System.Drawing.Color]::FromArgb(80, 220, 120)
    $arc = New-Object System.Drawing.Pen($green, 17)
    $arc.StartCap = $arc.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    foreach ($rad in 42, 76) { $g.DrawArc($arc, 212 - $rad, 44 - $rad, $rad * 2, $rad * 2, 100, 70) }
    $g.FillEllipse((New-Object System.Drawing.SolidBrush($green)), 196, 28, 32, 32)

    $g.Dispose()
    return $bmp
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$pngs = foreach ($s in $sizes) {
    $bmp = New-IconImage $s
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    , $ms.ToArray()
}

# ICO file: header, one 16-byte directory entry per image, then the PNG data
$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter($out)
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $dim = [byte]($sizes[$i] % 256)          # 0 means 256
    $w.Write($dim); $w.Write($dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]$pngs[$i].Length); $w.Write([uint32]$offset)
    $offset += $pngs[$i].Length
}
foreach ($p in $pngs) { $w.Write($p) }
$w.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'lbe-mini-gpsdo-control.ico'), $out.ToArray())

if ($Preview) {
    $sheet = New-Object System.Drawing.Bitmap(420, 280)
    $g = [System.Drawing.Graphics]::FromImage($sheet)
    $g.Clear([System.Drawing.Color]::FromArgb(128, 128, 128))
    $x = 8
    $g.DrawImage((New-IconImage 256), 8, 8)
    $y = 8
    foreach ($s in 64, 48, 32, 24, 16) { $g.DrawImage((New-IconImage $s), 300, $y); $y += $s + 8 }
    $g.Dispose()
    $sheet.Save($Preview)
}
"lbe-mini-gpsdo-control.ico written"
