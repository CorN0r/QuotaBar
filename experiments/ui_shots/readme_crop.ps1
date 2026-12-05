# readme_crop.ps1 -- crop a capture. -AutoBottom N cuts at (last non-uniform row) + N, i.e. trims
# the empty area under the content; give -H explicitly when a full-height divider defeats that.
#   -In a.png -Out b.png [-X -Y -W -H] [-AutoBottom 48]
# ASCII only on purpose: PowerShell 5.1 parses BOM-less files as ANSI.
param(
    [Parameter(Mandatory=$true)][string]$In,
    [Parameter(Mandatory=$true)][string]$Out,
    [int]$X = 0, [int]$Y = 0, [int]$W = 0, [int]$H = 0,
    [int]$AutoBottom = -1      # >0: H = (last non-uniform row) + AutoBottom, scanning from the bottom
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$src = New-Object System.Drawing.Bitmap($In)
$rect = New-Object System.Drawing.Rectangle(0, 0, $src.Width, $src.Height)
$data = $src.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$bytes = New-Object byte[] ($data.Stride * $src.Height)
[System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
$stride = $data.Stride
$src.UnlockBits($data)
function RowUniform([int]$y) {
    $base = $y * $stride
    $c0 = [BitConverter]::ToInt32($bytes, $base)
    for ($x = 4; $x -lt $src.Width; $x += 2) { if ([BitConverter]::ToInt32($bytes, $base + $x * 4) -ne $c0) { return $false } }
    return $true
}
if ($AutoBottom -gt 0) {
    $last = -1
    for ($row = $src.Height - 1; $row -ge 0; $row--) { if (-not (RowUniform $row)) { $last = $row; break } }
    if ($last -lt 0) { throw 'image is blank' }
    $H = [Math]::Min($src.Height - $Y, $last + 1 + $AutoBottom)
    "auto bottom: last content row = $last -> height $H"
}
if ($W -le 0) { $W = $src.Width - $X }
if ($H -le 0) { $H = $src.Height - $Y }
$dst = $src.Clone((New-Object System.Drawing.Rectangle($X, $Y, $W, $H)), [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$dst.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
"cropped: $Out ($W x $H) from ($X,$Y)"
# corner alpha probe (for popups with rounded corners)
$c = $dst.GetPixel(0, 0); "corner pixel alpha=$($c.A)"
$dst.Dispose(); $src.Dispose()
