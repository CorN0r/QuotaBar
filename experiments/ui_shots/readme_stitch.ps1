# readme_stitch.ps1 -- join two PrintWindow frames of a scrolling page (top of page + scrolled to
# the bottom) into one tall image. Rows of the band [BandY0, BandY1) are matched to find the exact
# scroll offset (expect "row diff 0"); a uniform background row near -Cut is used as the splice line.
#   -Top a.png -Bottom b.png -Out c.png [-BandY0 1250 -BandY1 1450 -Min 600 -Max 1200 -Cut 1170]
# ASCII only on purpose: PowerShell 5.1 parses BOM-less files as ANSI.
param(
    [Parameter(Mandatory=$true)][string]$Top,
    [Parameter(Mandatory=$true)][string]$Bottom,
    [Parameter(Mandatory=$true)][string]$Out,
    [int]$BandY0 = 1250, [int]$BandY1 = 1450, [int]$Min = 600, [int]$Max = 1200, [int]$Cut = 1170
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
function Load([string]$path) {
    $bmp = New-Object System.Drawing.Bitmap($path)
    $w = $bmp.Width; $h = $bmp.Height
    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $bytes = New-Object byte[] ($data.Stride * $h)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
    $bmp.UnlockBits($data)
    return @{ bmp = $bmp; w = $w; h = $h; stride = $data.Stride; bytes = $bytes }
}
$a = Load $Top; $b = Load $Bottom
if ($a.w -ne $b.w) { throw "width mismatch $($a.w) vs $($b.w)" }
$w = $a.w
function RowDiff($img1, $y1, $img2, $y2, $x0, $x1) {
    $base1 = $y1 * $img1.stride; $base2 = $y2 * $img2.stride
    $diff = 0L
    for ($x = $x0; $x -lt $x1; $x += 4) {
        $i1 = $base1 + $x * 4; $i2 = $base2 + $x * 4
        $diff += [Math]::Abs([int]$img1.bytes[$i1] - [int]$img2.bytes[$i2]) + [Math]::Abs([int]$img1.bytes[$i1+1] - [int]$img2.bytes[$i2+1]) + [Math]::Abs([int]$img1.bytes[$i1+2] - [int]$img2.bytes[$i2+2])
    }
    return $diff
}
# 1) exact overlap: bottom row = top row - offset
$best = -1; $bestDiff = [long]::MaxValue
for ($o = $Min; $o -le $Max; $o++) {
    $d = 0L
    for ($y = $BandY0; $y -lt $BandY1; $y += 10) { $d += (RowDiff $a $y $b ($y - $o) 230 1450) }
    if ($d -lt $bestDiff) { $bestDiff = $d; $best = $o }
}
"offset=$best (row diff $bestDiff)"
# 2) verify the splice rows are uniform background in both images
function RowUniform($img, $y) {
    $base = $y * $img.stride
    $c0 = ($img.bytes[$base] -shl 16) -bor ($img.bytes[$base+1] -shl 8) -bor $img.bytes[$base+2]
    for ($x = 4; $x -lt $img.w; $x += 4) {
        $i = $base + $x * 4
        $c = ($img.bytes[$i] -shl 16) -bor ($img.bytes[$i+1] -shl 8) -bor $img.bytes[$i+2]
        if ($c -ne $c0) { return $false }
    }
    return $true
}
$cutTop = -1
for ($r = [Math]::Max(0, $Cut - 120); $r -le [Math]::Min($a.h - 1, $Cut + 120); $r++) {
    if ((RowUniform $a $r) -and (RowUniform $b ($r - $best))) { $cutTop = $r; break }
}
if ($cutTop -lt 0) { throw "no uniform splice row near $Cut" }
$cutBot = $cutTop - $best
"cut: top row $cutTop uniform=$(RowUniform $a $cutTop) | bottom row $cutBot uniform=$(RowUniform $b $cutBot)"
# 3) splice: top[0..cutTop) + bottom[cutBot..h)
$finalH = $cutTop + ($b.h - $cutBot)
$dst = New-Object System.Drawing.Bitmap($w, $finalH, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$rect = New-Object System.Drawing.Rectangle(0, 0, $w, $finalH)
$od = $dst.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::WriteOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$rowBytes = $w * 4
$buf = New-Object byte[] ($od.Stride * $finalH)
$y = 0
for ($r = 0; $r -lt $cutTop; $r++, $y++) { [Array]::Copy($a.bytes, $r * $a.stride, $buf, $y * $od.Stride, $rowBytes) }
for ($r = $cutBot; $r -lt $b.h; $r++, $y++) { [Array]::Copy($b.bytes, $r * $b.stride, $buf, $y * $od.Stride, $rowBytes) }
[System.Runtime.InteropServices.Marshal]::Copy($buf, 0, $od.Scan0, $buf.Length)
$dst.UnlockBits($od)
$dst.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
"stitched: $Out ($w x $finalH)"
$dst.Dispose(); $a.bmp.Dispose(); $b.bmp.Dispose()
