<#
.SYNOPSIS
  Runs the start screen's ten-minute race several times in a row with robot drivers and judges each race.

.DESCRIPTION
  Builds nothing. Takes the PC-wide editor lock (scripts\editor.ps1), starts the game in a 1920x1080 window
  with -OsdsRaceRepeat (UOsdsRaceRobot) and -OsdsRaceBot, and reads its RACEROBOT lines. The robot starts the
  race with the same call as the start screen's row: the trip to the track and the change of car are part of the test.

  A race passes when the player's car takes the flag 9 to 12 minutes after the grid is placed (pace laps
  included), every car of 12 finishes, no car had to be put back on the track after it stood still (on the track,
  past its edge or on its roof), and 95 % of the frames took 33.3 ms or less. Cars put back while they still
  moved off the track are counted, not judged.

  Prints one line a race, one "ERROR <reason>" line per failure, the totals and the full log's path.
  Exit 0 passed, 1 failed, 2 no usable result.

  -CVars runs the races with console variables at other values, -GameExe in a packaged Development game (a
  Shipping game writes no log). The log of the run before is kept in Saved\RaceRobot\Earlier (the newest 20).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\race-robot.ps1
  powershell -ExecutionPolicy Bypass -File scripts\race-robot.ps1 -Races 1 -CVars "osds.Vehicle.FarPhysics=0,t.MaxFPS=30" -MaxP95Ms 40
  powershell -ExecutionPolicy Bypass -File scripts\race-robot.ps1 -GameExe C:\osds-pkg\m0\Windows\OSDS.exe
  powershell -ExecutionPolicy Bypass -File scripts\race-robot.ps1 -Log Saved\RaceRobot\race-robot.log   # judge an old log, no game
#>
param(
    [ValidateRange(1, 100)][int]$Races = 5,
    # A quick race's id in data\racing\quick.json.
    [string]$Race = 'bristol-ten',
    [double]$MinMinutes = 9,
    [double]$MaxMinutes = 12,
    [int]$Cars = 12,
    [double]$MaxP95Ms = 33.3,
    # Judge this log only: starts nothing.
    [string]$Log = '',
    # Console variables for the game: "osds.Vehicle.FarPhysics=0", or several with commas (as in check.ps1).
    [ValidatePattern('^([\w.]+=[-\w.]+(,[\w.]+=[-\w.]+)*)?$')][string]$CVars = '',
    # Race in this packaged Development game instead of the editor build.
    [string]$GameExe = '',
    [int]$LockTimeoutMinutes = 60,
    # Print the program and its arguments and stop: starts nothing.
    [switch]$PrintOnly
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Errors = @()
if (-not $Log) {
    . (Join-Path $PSScriptRoot 'EditorLock.ps1')
    . (Join-Path $PSScriptRoot 'CheckLib.ps1')
    if ($GameExe) {
        if (-not (Test-Path -LiteralPath $GameExe -PathType Leaf)) { Write-Host "ERROR no packaged game at $GameExe"; exit 2 }
        $GameExe = (Resolve-Path -LiteralPath $GameExe).Path
    }
    $env:UE_SKIP_UBT_SDK_SETUP = '1'
    $Out = Join-Path $Root 'Saved\RaceRobot'
    $Log = Join-Path $Out 'race-robot.log'
    $GameArgs = @(if (-not $GameExe) { '-game' })
    $GameArgs += @('-OsdsWorld', "-OsdsQuickRace=$Race", "-OsdsRaceRepeat=$Races", '-OsdsRaceBot', '-OsdsNoUpdateCheck',
        '-windowed', '-ResX=1920', '-ResY=1080', '-OsdsWindowRes=1920x1080', '-nosplash', '-log', "-abslog=$Log")
    if ($CVars) { $GameArgs += "-ExecCmds=$(ConvertTo-ExecCmds $CVars)" }
    if ($GameExe) { $GameArgs += '-unattended' }
    $Minutes = 30 + 20 * $Races
    if ($PrintOnly) { Write-Host "$(if ($GameExe) { $GameExe } else { 'editor.ps1' }) $($GameArgs -join ' | ')"; exit 0 }
    New-Item -ItemType Directory -Force $Out | Out-Null
    try { $Kept = Save-EarlierLog $Log } catch { Write-Host "ERROR $($_.Exception.Message)"; exit 2 }
    if ($Kept) { Write-Host "The log of the run before is kept: $Kept" }
    Write-Host "Race robot: $Races x $Race$(if ($CVars) { " with $CVars" })$(if ($GameExe) { " in $GameExe" })"
    if ($GameExe) {
        if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes $LockTimeoutMinutes -Why "race robot of $GameExe")) { Write-Host 'ERROR the lock was not free in time'; exit 2 }
        $Code = 4
        try {
            # Quoted whole where there is a space; the game puts the quotes round the value itself.
            $Game = Start-Process -FilePath $GameExe -ArgumentList (@($GameArgs | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' ') -PassThru
            $Handle = $Game.Handle # without it Windows PowerShell gives no exit code
            if ($Game.WaitForExit($Minutes * 60000)) { $Code = $Game.ExitCode } else { Stop-ProcessTree -ProcessId $Game.Id }
        }
        finally { Exit-EditorLock }
    }
    else {
        & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'editor.ps1') -TimeoutMinutes $Minutes -LockTimeoutMinutes $LockTimeoutMinutes @GameArgs | Out-Null
        $Code = $LASTEXITCODE
    }
    if ($Code -ne 0) { $Errors += "the game run ended with exit code $Code (4: timed out)" }
}
if (-not (Test-Path $Log)) { Write-Host "ERROR no log at $Log"; exit 2 }

$Pattern = 'RACEROBOT race (\d+) of (\d+): end=(\w+) minutes=([\d.]+) green=([\d.]+) cars=(\d+) finishers=(\d+) stuck=(\d+) off=(\d+) laps=(\d+) p95ms=([\d.]+)'
$Found = @(Select-String -Path $Log -Pattern $Pattern)
$Passed = 0
$Asked = $Races
foreach ($L in $Found) {
    $M = $L.Matches[0].Groups
    $N = [int]$M[1].Value
    $Asked = [int]$M[2].Value
    $Minutes = [double]$M[4].Value
    $P95 = [double]$M[11].Value
    $Bad = @()
    if ($M[3].Value -ne 'flag') { $Bad += "it ended by $($M[3].Value), not by the flag" }
    if ($Minutes -lt $MinMinutes -or $Minutes -gt $MaxMinutes) { $Bad += "$($M[4].Value) min, not $MinMinutes to $MaxMinutes" }
    if ([int]$M[6].Value -ne $Cars) { $Bad += "$($M[6].Value) cars at the end, not $Cars" }
    if ([int]$M[7].Value -ne $Cars) { $Bad += "$($M[7].Value) of $Cars cars finished" }
    if ([int]$M[8].Value -ne 0) { $Bad += "$($M[8].Value) stuck car(s) put back" }
    if ($P95 -le 0 -or $P95 -gt $MaxP95Ms) { $Bad += "95 % of frames within $($M[11].Value) ms, not $MaxP95Ms" }
    Write-Host ("  race {0}: {1} min ({2} from the green), {3} of {4} cars finished, stuck {5}, off {6}, {7} laps, p95 {8} ms  {9}" -f
        $N, $M[4].Value, $M[5].Value, $M[7].Value, $M[6].Value, $M[8].Value, $M[9].Value, $M[10].Value, $M[11].Value, $(if ($Bad.Count) { 'FAIL' } else { 'ok' }))
    if ($Bad.Count) { $Errors += @($Bad | ForEach-Object { "race ${N}: $_" }) } else { $Passed++ }
}
$Done = Select-String -Path $Log -Pattern 'RACEROBOT done: (.*)$' | Select-Object -Last 1
if ($Found.Count -lt $Asked) { $Errors += "$($Found.Count) of $Asked races ran$(if ($Done) { ': ' + $Done.Matches[0].Groups[1].Value })" }
foreach ($E in $Errors) { Write-Host "ERROR $E" }
Write-Host "Race robot: $Passed of $Asked passed. Full log: $Log"
if ($Found.Count -eq 0) { exit 2 }
if ($Errors.Count) { exit 1 }
exit 0
