# Renders the MPC 3060 icon: a cream MPC3000-style faceplate over a charcoal
# MPC60 chassis, with a green LCD strip and the 3060 model number.
# Produces icon-256.png / icon-32.png for JUCE plus a multi-size icon.ico for
# the Windows installer and shortcuts.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function RoundRect([System.Drawing.Graphics]$gr, [System.Drawing.Brush]$b,
                   [float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    $gr.FillPath($b, $p)
    $p.Dispose()
}

function New-IconBitmap([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = $size / 1024.0

    $charcoal = [System.Drawing.Color]::FromArgb(255, 18, 19, 23)
    $charcoal2 = [System.Drawing.Color]::FromArgb(255, 40, 42, 48)
    $cream = [System.Drawing.Color]::FromArgb(255, 216, 208, 190)
    $creamDim = [System.Drawing.Color]::FromArgb(255, 184, 175, 154)
    $ink = [System.Drawing.Color]::FromArgb(255, 26, 27, 31)
    $amber = [System.Drawing.Color]::FromArgb(255, 242, 163, 58)
    $green = [System.Drawing.Color]::FromArgb(255, 66, 148, 76)
    $greenDark = [System.Drawing.Color]::FromArgb(255, 11, 34, 16)

    # Charcoal chassis.
    $b = New-Object System.Drawing.SolidBrush($charcoal)
    RoundRect $g $b 0 0 $size $size (110 * $s)
    $b.Dispose()

    # Brass/amber edge line.
    $edge = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(255, 120, 92, 44), (8 * $s))
    $g.DrawPath($edge, (New-Object System.Drawing.Drawing2D.GraphicsPath))
    $edge.Dispose()

    # Cream MPC3000-style faceplate.
    $b = New-Object System.Drawing.SolidBrush($cream)
    RoundRect $g $b (70 * $s) (92 * $s) (884 * $s) (760 * $s) (56 * $s)
    $b.Dispose()

    # Top charcoal strip (MPC60 dark header).
    $b = New-Object System.Drawing.SolidBrush($charcoal2)
    RoundRect $g $b (70 * $s) (92 * $s) (884 * $s) (150 * $s) (56 * $s)
    $b.Dispose()
    $b = New-Object System.Drawing.SolidBrush($cream)
    RoundRect $g $b (70 * $s) (190 * $s) (884 * $s) (60 * $s) (8 * $s)
    $b.Dispose()

    # Header LEDs.
    $led = New-Object System.Drawing.SolidBrush($amber)
    $g.FillEllipse($led, 118 * $s, 137 * $s, 54 * $s, 54 * $s)
    $g.FillEllipse($led, 192 * $s, 137 * $s, 30 * $s, 30 * $s)
    $led.Dispose()

    # Header text bars.
    $b = New-Object System.Drawing.SolidBrush($creamDim)
    $g.FillRectangle($b, 286 * $s, 146 * $s, 470 * $s, 12 * $s)
    $g.FillRectangle($b, 286 * $s, 172 * $s, 330 * $s, 9 * $s)
    $b.Dispose()

    # Green LCD window.
    $b = New-Object System.Drawing.SolidBrush($greenDark)
    RoundRect $g $b (118 * $s) (250 * $s) (788 * $s) (185 * $s) (18 * $s)
    $b.Dispose()
    $b = New-Object System.Drawing.SolidBrush($green)
    $g.FillRectangle($b, 148 * $s, 282 * $s, 728 * $s, 10 * $s)
    $g.FillRectangle($b, 148 * $s, 310 * $s, 560 * $s, 8 * $s)
    $g.FillRectangle($b, 148 * $s, 338 * $s, 640 * $s, 8 * $s)
    $g.FillRectangle($b, 148 * $s, 366 * $s, 420 * $s, 8 * $s)
    $b.Dispose()

    # 3060 numerals.
    $font = New-Object System.Drawing.Font('Arial Black', (250 * $s), [System.Drawing.FontStyle]::Bold,
                                         [System.Drawing.GraphicsUnit]::Pixel)
    $fmt = New-Object System.Drawing.StringFormat
    $fmt.Alignment = [System.Drawing.StringAlignment]::Center
    $fmt.LineAlignment = [System.Drawing.StringAlignment]::Center
    $textBrush = New-Object System.Drawing.SolidBrush($ink)
    $rect = New-Object System.Drawing.RectangleF((70 * $s), (445 * $s), (884 * $s), (290 * $s))
    $g.DrawString('3060', $font, $textBrush, $rect, $fmt)
    $textBrush.Dispose()
    $font.Dispose()
    $fmt.Dispose()

    # Amber rule under the numerals.
    $b = New-Object System.Drawing.SolidBrush($amber)
    RoundRect $g $b (300 * $s) (744 * $s) (424 * $s) (22 * $s) (11 * $s)
    $b.Dispose()

    # Three mini pad blocks (the 4x4 grid, abstracted for small sizes).
    for ($i = 0; $i -lt 4; $i++) {
        $x = (348 + $i * 82) * $s
        $col = if ($i -eq 1) { $amber } else { $charcoal2 }
        $b = New-Object System.Drawing.SolidBrush($col)
        RoundRect $g $b $x (797 * $s) (58 * $s) (34 * $s) (7 * $s)
        $b.Dispose()
    }

    $g.Dispose()
    return $bmp
}

# Master and display PNGs.
$master = New-IconBitmap 1024
$master.Save((Join-Path $PSScriptRoot 'icon-1024.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$master.Dispose()

$sizes = @(256, 128, 64, 48, 32, 16)
$pngs = @{}
foreach ($sz in $sizes) {
    $bmp = New-IconBitmap $sz
    $path = Join-Path $PSScriptRoot ("icon-{0}.png" -f $sz)
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs[$sz] = [System.IO.File]::ReadAllBytes($path)
    $bmp.Dispose()
}

# Build a Vista+ ICO with PNG-compressed entries.
$ms = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($ms)
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
foreach ($sz in $sizes) {
    $bytes = $pngs[$sz]
    $dim = if ($sz -ge 256) { 0 } else { $sz }
    $bw.Write([Byte]$dim); $bw.Write([Byte]$dim)
    $bw.Write([Byte]0); $bw.Write([Byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$bytes.Length); $bw.Write([UInt32]$offset)
    $offset += $bytes.Length
}
foreach ($sz in $sizes) { $bw.Write($pngs[$sz]) }
$bw.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'icon.ico'), $ms.ToArray())
$bw.Dispose(); $ms.Dispose()

Write-Output "icon.ico + icon-1024/256/128/64/48/32/16.png written to $PSScriptRoot"
