<#
.SYNOPSIS
  The screen a speed test ran on, and whether it held the game back. Dot-source it.

.DESCRIPTION
  With the wait for the screen on (osds.VSync, r.VSync), a frame can never be shorter than one refresh. Over Remote
  Desktop the screen refreshed at 32 Hz and every drive read 31.25 ms (2026-12-21). A timed drive turns the wait and the
  frame cap off ($script:TimedDriveArgs) and its report names the screen and says when the result was still limited.
  The screen is the main one: a game window on another screen is not looked for.
#>

# Both are read by OsdsFramePacing::Apply, which puts a cap back over t.MaxFPS=0. Give them before -ExtraArgs: of two
# values the later one wins.
$script:TimedDriveArgs = @('-DPCVars=osds.VSync=0,osds.FrameCap=0')

function Get-ScreenInfo {
    # The main screen's name, size and refresh rate, and whether this is a Remote Desktop session. $null fields: not read.
    $Info = [pscustomobject]@{ name = $null; refresh_hz = $null; width = $null; height = $null; remote = $null }
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $Info.remote = [System.Windows.Forms.SystemInformation]::TerminalServerSession
        if (-not ('OsdsScreen' -as [type])) {
            Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class OsdsScreen
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Device { public int Size; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Text; public int Flags; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Id; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Key; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Mode { [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name; public short Spec, Driver, Size, Extra; public int Fields, X, Y, Orientation, FixedOutput; public short Color, Duplex, YRes, TT, Collate; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Form; public short LogPixels; public int Bits, Width, Height, Flags, Hz, A, B, C, D, E, F, G, H; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplayDevicesW(string device, int index, ref Device info, int flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string device, int mode, ref Mode info);
    // Main screen: "adapter / monitor|width|height|Hz", or null.
    public static string MainScreen()
    {
        for (int i = 0; ; i++)
        {
            var d = new Device(); d.Size = Marshal.SizeOf(d);
            if (!EnumDisplayDevicesW(null, i, ref d, 0)) return null;
            if ((d.Flags & 4) == 0) continue;
            var m = new Mode(); m.Size = (short)Marshal.SizeOf(m);
            if (!EnumDisplaySettingsW(d.Name, -1, ref m)) return null;
            var s = new Device(); s.Size = Marshal.SizeOf(s);
            string text = EnumDisplayDevicesW(d.Name, 0, ref s, 0) ? d.Text + " / " + s.Text : d.Text;
            return text + "|" + m.Width + "|" + m.Height + "|" + m.Hz;
        }
    }
}
'@
        }
        $Main = [OsdsScreen]::MainScreen()
        if ($Main) {
            $Parts = $Main -split '\|'
            $Info.name = $Parts[0]; $Info.width = [int]$Parts[-3]; $Info.height = [int]$Parts[-2]
            # 0 and 1 mean "the driver's default": no rate.
            if ([int]$Parts[-1] -gt 1) { $Info.refresh_hz = [int]$Parts[-1] }
        }
    } catch { Write-Host "WARNING: the screen was not read: $_" }
    return $Info
}

function Get-ScreenVerdict($Before, $After, $Stats) {
    # Did the screen or the frame cap hold the frames back? $Stats is the run's preflight.json. limited, free or unknown.
    # The 3 % is an estimate: a held frame lands on the refresh to within about 1 %.
    $Answer = { param($V, $Why) [pscustomobject]@{ verdict = $V; why = $Why; before = $Before; after = $After } }
    $P50 = [double]$Stats.frame_p50_ms
    if (-not $Stats -or $P50 -le 0 -or $null -eq $Stats.vsync -or $null -eq $Stats.max_fps) { return & $Answer 'unknown' 'the game did not say its median frame time, wait and cap' }
    $Cap = [double]$Stats.max_fps
    if ($Cap -gt 0 -and $P50 -le 1.03 * 1000 / $Cap) { return & $Answer 'limited' "the frame cap of $Cap fps was on and the median frame is $P50 ms" }
    $Rates = @($Before.refresh_hz, $After.refresh_hz | Where-Object { $_ } | Select-Object -Unique)
    if (-not $Rates.Count) {
        if ($Stats.vsync) { return & $Answer 'unknown' 'the wait for the screen was on and its refresh rate was not read' }
        return & $Answer 'free' 'no wait and no cap; the refresh rate was not read'
    }
    foreach ($Hz in $Rates) {
        $Period = 1000 / $Hz
        # Waiting, a frame lasts a whole number of refreshes.
        $Whole = [math]::Max(1, [math]::Round($P50 / $Period))
        $OnBeat = [math]::Abs($P50 - $Whole * $Period) -le 0.03 * $Whole * $Period
        if ($Stats.vsync -and ($OnBeat -or $P50 -lt $Period)) { return & $Answer 'limited' "the game waited for the $Hz Hz screen and the median frame is $P50 ms" }
        if (-not $Stats.vsync -and $Whole -eq 1 -and $OnBeat) { return & $Answer 'unknown' "the wait was off, yet the median frame, $P50 ms, is one refresh of the $Hz Hz screen" }
    }
    return & $Answer 'free' "median frame $P50 ms, not on the screen's beat"
}

function Save-ScreenVerdict([string]$RunDir, $Before, $Stats) {
    # After a drive: the verdict, kept as screen.json beside the drive.
    $Screen = Get-ScreenVerdict $Before (Get-ScreenInfo) $Stats
    try { $Screen | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $RunDir 'screen.json') } catch { Write-Host "WARNING: screen.json was not saved: $_" }
    return $Screen
}

function Get-ScreenText($Screen) {
    # One line for a report.
    if (-not $Screen) { return 'Screen not recorded: speed not comparable' }
    $One = { param($S) "$(if ($S.name) { $S.name } else { 'unknown screen' }), $(if ($S.refresh_hz) { "$($S.refresh_hz) Hz" } else { 'refresh rate not read' })$(if ($S.remote) { ', REMOTE SESSION' } elseif ($null -eq $S.remote) { ', remote or not: not read' })" }
    $Text = "Screen: $(& $One $Screen.before)"
    if ((& $One $Screen.before) -ne (& $One $Screen.after)) { $Text += "; at the end: $(& $One $Screen.after)" }
    if ($Screen.verdict -eq 'limited') { return "$Text - LIMITED BY THE SCREEN OR THE CAP, speed not comparable ($($Screen.why))" }
    if ($Screen.verdict -ne 'free') { return "$Text - UNKNOWN whether the screen limited it, speed not comparable ($($Screen.why))" }
    return "$Text - not limited by it ($($Screen.why))"
}
