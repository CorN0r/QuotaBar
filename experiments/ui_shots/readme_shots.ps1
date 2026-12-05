# readme_shots.ps1 -- helpers to re-shoot the README screenshots (docs/screenshots) against the
# running QuotaBar instance. Written for the 2026-12 UI (detail window + Quick Peek flyout).
# ASCII only on purpose: PowerShell 5.1 parses BOM-less files as ANSI.
#
#   -Action list                                      top-level windows of the QuotaBar process
#   -Action capture   [-Hwnd h] [-Class c] -Out file  PrintWindow(PW_RENDERFULLCONTENT) of a window
#   -Action region    -X -Y -W -H -Out file           CopyFromScreen (taskbar crop)
#   -Action click     [-Hwnd h] [-Class c] -X -Y [-ClientCoords]   post LBUTTONDOWN/UP (image coords)
#   -Action wheel     [-Hwnd h] -X -Y -W notches      post WM_MOUSEWHEEL (W > 0 scrolls down)
#   -Action move      [-Hwnd h] -X -Y -W -H           MoveWindow
#   -Action foreground [-Hwnd h]
#
# Typical flow (main window class QuotaBarDetailWnd; custom frame, so image coords == client coords):
#   start QuotaBar.exe a second time -> the running instance shows its main window
#   capture overview -> click a nav tab -> capture / wheel down / capture -> stitch -> crop
#   the taskbar slot is child window QuotaBarSlotWnd of Shell_TrayWnd: post WM_LBUTTONUP to it to
#   toggle QuotaBarFlyoutWnd (it takes the foreground); capture, then toggle again to hide it
# The process is made PER_MONITOR_AWARE_V2 so rects and clicks are physical pixels.
# PowerShell variables are case-insensitive: never name a local $h / $y / $out next to params $H / $Y / $Out.
param(
    [Parameter(Mandatory=$true)][string]$Action,
    [int]$Hwnd = 0,
    [string]$Out = '',
    [int]$X = 0, [int]$Y = 0, [int]$W = 0, [int]$H = 0,
    [string]$Class = 'QuotaBarDetailWnd',
    [switch]$ClientCoords
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class QB {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int hh, bool repaint);
    [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
    [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    public static List<IntPtr> Windows(uint pid) {
        var list = new List<IntPtr>();
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid) list.Add(h); return true; }, IntPtr.Zero);
        return list;
    }
    public static string Cls(IntPtr h) { var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString(); }
    public static string Title(IntPtr h) { var sb = new StringBuilder(256); GetWindowTextW(h, sb, 256); return sb.ToString(); }
    public static IntPtr MakeL(int x, int y) { return (IntPtr)((y << 16) | (x & 0xFFFF)); }
}
'@
$dpiOk = [QB]::SetProcessDpiAwarenessContext([IntPtr](-4))   # PER_MONITOR_AWARE_V2 (ignored if already set)
$proc = @(Get-Process QuotaBar -ErrorAction SilentlyContinue)
if ($proc.Count -ne 1) { throw "expected exactly one QuotaBar process, found $($proc.Count)" }
$pid1 = [uint32]$proc[0].Id

function Find-ByClass([string]$cls) {
    $best = [IntPtr]::Zero
    foreach ($h in [QB]::Windows($pid1)) {
        if ([QB]::Cls($h) -eq $cls) { $best = $h }   # last wins (most recently created)
    }
    return $best
}
function Save-Bitmap($bmp, [string]$path) {
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    # blank check: sample a grid of pixels
    $set = New-Object 'System.Collections.Generic.HashSet[int]'
    $alphas = 0
    for ($yy = 0; $yy -lt $bmp.Height; $yy += [Math]::Max(1, [int]($bmp.Height / 24))) {
        for ($xx = 0; $xx -lt $bmp.Width; $xx += [Math]::Max(1, [int]($bmp.Width / 24))) {
            $c = $bmp.GetPixel($xx, $yy); [void]$set.Add($c.ToArgb()); if ($c.A -lt 250) { $alphas++ }
        }
    }
    "saved $path ($($bmp.Width) x $($bmp.Height)) distinct-sample-colors=$($set.Count) low-alpha-samples=$alphas"
}

switch ($Action) {
    'list' {
        foreach ($hw in [QB]::Windows($pid1)) {
            $r = New-Object QB+RECT
            [void][QB]::GetWindowRect($hw, [ref]$r)
            $c = New-Object QB+RECT
            [void][QB]::GetClientRect($hw, [ref]$c)
            $p = New-Object QB+POINT
            [void][QB]::ClientToScreen($hw, [ref]$p)
            $vis = [QB]::IsWindowVisible($hw); $ico = [QB]::IsIconic($hw)
            "hwnd=$([int64]$hw) class=$([QB]::Cls($hw)) title='$([QB]::Title($hw))' visible=$vis iconic=$ico rect=($($r.L),$($r.T))-($($r.R),$($r.B)) client=$($c.R)x($c.B) clientOrigin=($($p.X),$($p.Y)) dpi=$([QB]::GetDpiForWindow($hw)) fg=$([QB]::GetForegroundWindow() -eq $hw)"
        }
    }
    'capture' {
        $hw = if ($Hwnd -ne 0) { [IntPtr]$Hwnd } else { Find-ByClass $Class }
        if ($hw -eq [IntPtr]::Zero) { throw "no window of class $Class" }
        $r = New-Object QB+RECT
        [void][QB]::GetWindowRect($hw, [ref]$r)
        $ww = $r.R - $r.L; $wh = $r.B - $r.T
        if ($ww -le 0 -or $wh -le 0) { throw "bad rect $ww x $wh" }
        $bmp = New-Object System.Drawing.Bitmap($ww, $wh, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $hdc = $g.GetHdc()
        $ok = [QB]::PrintWindow($hw, $hdc, 2)   # PW_RENDERFULLCONTENT
        $g.ReleaseHdc($hdc); $g.Dispose()
        "hwnd=$([int64]$hw) class=$([QB]::Cls($hw)) visible=$([QB]::IsWindowVisible($hw)) printwindow=$ok"
        Save-Bitmap $bmp $Out
        $bmp.Dispose()
    }
    'region' {
        $bmp = New-Object System.Drawing.Bitmap($W, $H, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($X, $Y, 0, 0, (New-Object System.Drawing.Size($W, $H)), [System.Drawing.CopyPixelOperation]::SourceCopy)
        $g.Dispose()
        Save-Bitmap $bmp $Out
        $bmp.Dispose()
    }
    'click' {
        $hw = if ($Hwnd -ne 0) { [IntPtr]$Hwnd } else { Find-ByClass $Class }
        if ($hw -eq [IntPtr]::Zero) { throw "no window of class $Class" }
        $cx = $X; $cy = $Y
        if (-not $ClientCoords) {
            # convert window-image coords -> client coords
            $r = New-Object QB+RECT; [void][QB]::GetWindowRect($hw, [ref]$r)
            $p = New-Object QB+POINT; [void][QB]::ClientToScreen($hw, [ref]$p)
            $cx = $X - ($p.X - $r.L); $cy = $Y - ($p.Y - $r.T)
        }
        [void][QB]::PostMessage($hw, 0x0200, [IntPtr]0, [QB]::MakeL($cx, $cy))       # WM_MOUSEMOVE
        Start-Sleep -Milliseconds 60
        [void][QB]::PostMessage($hw, 0x0201, [IntPtr]1, [QB]::MakeL($cx, $cy))       # WM_LBUTTONDOWN
        Start-Sleep -Milliseconds 90
        [void][QB]::PostMessage($hw, 0x0202, [IntPtr]0, [QB]::MakeL($cx, $cy))       # WM_LBUTTONUP
        "clicked hwnd=$([int64]$hw) at client ($cx,$cy)"
    }
    'move' {
        $hw = if ($Hwnd -ne 0) { [IntPtr]$Hwnd } else { Find-ByClass $Class }
        if ($hw -eq [IntPtr]::Zero) { throw "no window of class $Class" }
        $ok = [QB]::MoveWindow($hw, $X, $Y, $W, $H, $true)
        Start-Sleep -Milliseconds 400
        $r = New-Object QB+RECT; [void][QB]::GetWindowRect($hw, [ref]$r)
        "moved hwnd=$([int64]$hw) ok=$ok rect=($($r.L),$($r.T))-($($r.R),$($r.B))"
    }
    'wheel' {
        $hw = if ($Hwnd -ne 0) { [IntPtr]$Hwnd } else { Find-ByClass $Class }
        if ($hw -eq [IntPtr]::Zero) { throw "no window of class $Class" }
        $cx = $X; $cy = $Y
        $notches = $W   # positive = scroll down
        $step = if ($notches -gt 0) { -120 } else { 120 }
        $wp = [uint32]([int16]$step -band 0xFFFF) -shl 16
        for ($i = 0; $i -lt [Math]::Abs($notches); $i++) {
            [void][QB]::PostMessage($hw, 0x020A, [IntPtr][int64]$wp, [QB]::MakeL($cx, $cy))   # WM_MOUSEWHEEL
            Start-Sleep -Milliseconds 40
        }
        "wheel hwnd=$([int64]$hw) notches=$notches at client ($cx,$cy)"
    }
    'foreground' {
        $hw = if ($Hwnd -ne 0) { [IntPtr]$Hwnd } else { Find-ByClass $Class }
        if ($hw -eq [IntPtr]::Zero) { throw "no window of class $Class" }
        if ([QB]::IsIconic($hw)) { [void][QB]::ShowWindow($hw, 9) }
        $ok = [QB]::SetForegroundWindow($hw)
        Start-Sleep -Milliseconds 150
        "foreground hwnd=$([int64]$hw) set=$ok now=$([QB]::GetForegroundWindow() -eq $hw)"
    }
    default { throw "unknown action $Action" }
}
