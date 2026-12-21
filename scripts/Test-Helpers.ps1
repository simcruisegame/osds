<#
.SYNOPSIS
  Self-tests of the script helpers that need no Unreal (scripts\check.ps1 runs them first).

.DESCRIPTION
  Covers the low-impact rule (builds and tests start BelowNormal with fewer UBT actions while a GPU
  test runs, nothing changes otherwise), the test window size of Preflight (1920x1080 by default,
  'native' on request), and that preflight.ps1 and check.ps1 use them. Exit 0 when all pass.
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'ReviewLib.ps1')
$Failed = 0
function Assert-That([bool]$Condition, [string]$What) {
    if ($Condition) { Write-Host "  ok   $What" } else { Write-Host "  FAIL $What"; $script:Failed++ }
}

Write-Host 'Script helper tests'

# Low impact while a GPU test runs.
$env:OSDS_THROTTLE_ACTIONS = ''
$Idle = Get-LowImpactSettings -GpuTestRunning $false -Cores 8
Assert-That (-not $Idle.Throttle -and $Idle.Priority -eq 'Normal' -and $Idle.MaxParallelActions -eq 0) 'no GPU test: nothing changes'
$Busy = Get-LowImpactSettings -GpuTestRunning $true -Cores 8
Assert-That ($Busy.Throttle -and $Busy.Priority -eq 'BelowNormal' -and $Busy.MaxParallelActions -eq 4) 'GPU test on 8 cores: BelowNormal, 4 actions'
Assert-That ((Get-LowImpactSettings -GpuTestRunning $true -Cores 2).MaxParallelActions -eq 2) 'never fewer than 2 actions'
$env:OSDS_THROTTLE_ACTIONS = '3'
Assert-That ((Get-LowImpactSettings -GpuTestRunning $true -Cores 8).MaxParallelActions -eq 3) 'OSDS_THROTTLE_ACTIONS overrides the count'
$env:OSDS_THROTTLE_ACTIONS = ''

# Waits until the job says that it holds its lock: on a busy PC a job alone takes more than 2 s to start.
function Wait-JobHolds($Job) {
    $Until = (Get-Date).AddSeconds(60)
    while ((Receive-Job $Job -Keep) -notcontains 'held' -and (Get-Date) -lt $Until) { Start-Sleep -Milliseconds 100 }
}

# The lock probe sees a held lock and lets go of a free one.
$Name = $script:GpuTestLockName
$script:GpuTestLockName = "Global\OsdsGpuTestSelfTest$PID"
Assert-That (-not (Test-GpuTestLockHeld)) 'a lock nobody created is not held'
$Job = Start-Job -ArgumentList $script:GpuTestLockName -ScriptBlock {
    param($N)
    $M = New-Object System.Threading.Mutex($false, $N)
    [void]$M.WaitOne()
    'held'
    Start-Sleep -Seconds 8
}
Wait-JobHolds $Job
Assert-That (Test-GpuTestLockHeld) 'a lock another process holds is held'
Stop-Job $Job; Remove-Job $Job -Force
Start-Sleep -Milliseconds 500
Assert-That (-not (Test-GpuTestLockHeld)) 'a lock whose holder ended is free'

# A game that outlived the script that held the lock still uses the GPU.
Assert-That (Test-GameCommandLine '"C:\UE\UnrealEditor.exe" "D:\x\OSDS.uproject" -game -OsdsWorld') 'a game run is a game'
Assert-That (Test-GameCommandLine 'UnrealEditor.exe OSDS.uproject -Windowed -game') 'a game run with -game last is a game'
Assert-That (-not (Test-GameCommandLine 'UnrealEditor.exe D:\my-game\OSDS.uproject -game-x')) 'a folder or switch with "-game" in its name is not a game'
Assert-That (-not (Test-GameCommandLine 'UnrealEditor-Cmd.exe OSDS.uproject -game -nullrhi')) 'a game without graphics is left out'
$script:Looks = 0
Assert-That (Wait-NoTestGame -TimeoutMinutes 1 -PollSeconds 0.05 -Find { $script:Looks++; if ($script:Looks -lt 3) { [pscustomobject]@{ ProcessId = 7 } } }) 'a leftover game that ends lets the next test go on'
Assert-That ($script:Looks -eq 3) 'the next test waits until the leftover game has ended'
Assert-That (-not (Wait-NoTestGame -TimeoutMinutes 0.002 -PollSeconds 0.05 -Find { [pscustomobject]@{ ProcessId = 7 } })) 'a leftover game that stays makes the next test give up'
Assert-That ((Get-Content (Join-Path $PSScriptRoot 'EditorLock.ps1') -Raw) -match '\$GpuTest -and -not \(Wait-NoTestGame') 'every GPU test waits for leftover games'
$script:GpuTestLockName = $Name

# The build lock: held -> waits and names the holder at once; holder ended -> proceeds (issue #142).
$BName = "Global\OsdsBuildSelfTest$PID"
$BHolder = Join-Path ([IO.Path]::GetTempPath()) "osds-build-lock-$PID.txt"
Remove-Item $BHolder -ErrorAction SilentlyContinue
$Free = Enter-BuildLock -Name $BName -HolderFile $BHolder -PollSeconds 1 -TimeoutMinutes 1 -Why 'self-test'
Assert-That $Free 'a free build lock is taken at once'
Exit-BuildLock $BHolder
$Holder = Start-Job -ArgumentList $BName, $BHolder -ScriptBlock {
    param($N, $H)
    $M = New-Object System.Threading.Mutex($false, $N)
    [void]$M.WaitOne()
    "pid $PID, other session, since now" | Set-Content $H
    'held'
    Start-Sleep -Seconds 7
}
Wait-JobHolds $Holder
# 0.01 min = 0.6 s: a fractional timeout must not round down to "wait forever" or to zero tries.
$Out = Enter-BuildLock -Name $BName -HolderFile $BHolder -PollSeconds 0.3 -TimeoutMinutes 0.01 -Why 'self-test' 6>&1 | Out-String
Assert-That ($Out -match 'Waiting for build lock held by pid \d+, other session') 'a held build lock: says so at once and names the holder'
Assert-That ($Out -match 'Gave up' -and -not $script:BuildLock) 'a build lock that stays held is given up after a fractional-minute timeout, not taken'
$Out2 = Enter-BuildLock -Name $BName -HolderFile $BHolder -PollSeconds 1 -TimeoutMinutes 1 -Why 'self-test' 6>&1 | Out-String
Assert-That ($Out2 -match 'Waiting for build lock' -and $Out2 -match 'Build lock taken' -and $script:BuildLock) 'holder ended: the waiting build proceeds'
Exit-BuildLock $BHolder
Assert-That ((Get-BuildLockHolder $BHolder) -eq 'unknown') 'a released build lock names nobody'
Stop-Job $Holder -ErrorAction SilentlyContinue; Remove-Job $Holder -Force -ErrorAction SilentlyContinue
Remove-Item $BHolder -ErrorAction SilentlyContinue

# A holder note another process has open must not stop a lock being taken or released (a preflight died on this).
$Locked = Join-Path ([IO.Path]::GetTempPath()) "osds-locked-note-$PID.txt"
Set-Content $Locked 'pid 1, other'
$Stream = [System.IO.File]::Open($Locked, 'Open', 'ReadWrite', 'None')
try {
    $script:BuildLockName = "Global\OsdsBuildSelfTestC$PID"
    $Ok = Enter-BuildLock -Name $script:BuildLockName -HolderFile $Locked -PollSeconds 1 -TimeoutMinutes 1 -Why 'self-test' 6>&1 | Out-String
    Assert-That ($Ok -match 'Build lock taken' -and $Ok -match 'Could not write the lock note' -and $script:BuildLock) 'a holder note held open (FileShare.None): the build lock is still taken, with a warning'
    Exit-BuildLock $Locked
    Assert-That (-not $script:BuildLock) 'and released'
    Assert-That ((Get-BuildLockHolder $Locked) -eq 'unknown') 'an unreadable holder note reads as unknown'
}
finally { $Stream.Dispose() }
Write-LockNote $Locked 'pid 2, after'
Assert-That ((Get-BuildLockHolder $Locked) -eq 'pid 2, after') 'a holder note is written and read once free'
Remove-Item $Locked -ErrorAction SilentlyContinue

# Only exit 4 with the "already running" line is a queue case; any other failure is real.
$Running = @('Build.bat is already running, waiting for existing script to terminate...')
Assert-That (Test-BuildRefusedByOtherBuild $Running 4) 'exit 4 with "already running" is a queue case'
Assert-That (-not (Test-BuildRefusedByOtherBuild ($Running + 'error C2065: undeclared identifier') 6)) 'a compile error that also prints "already running" is a real failure'
Assert-That (-not (Test-BuildRefusedByOtherBuild $Running 1)) '"already running" with exit 1 is a real failure'
Assert-That (-not (Test-BuildRefusedByOtherBuild @('error C2065') 4)) 'exit 4 without "already running" is a real failure'
Assert-That (-not (Test-BuildRefusedByOtherBuild $Running 0)) 'a successful build is never retried'

# Invoke-LockedBuild with a fake Build.bat: retries the queue case, returns a real failure at once.
$Fake = Join-Path ([IO.Path]::GetTempPath()) "osds-fake-build-$PID.cmd"
$Count = Join-Path ([IO.Path]::GetTempPath()) "osds-fake-build-$PID.count"
Remove-Item $Count, "$Count.seen" -ErrorAction SilentlyContinue
Set-Content -Encoding ascii $Fake @"
@echo off
echo x>>"$Count"
echo %* >"$Count.args"
if not "%1"=="queue" ( echo error C2065: undeclared identifier & exit /b 6 )
if exist "$Count.seen" exit /b 0
echo seen>"$Count.seen"
echo Build.bat is already running, waiting for existing script to terminate...
exit /b 4
"@
$script:BuildLockName = "Global\OsdsBuildSelfTestB$PID"; $script:BuildLockHolderFile = $BHolder
$Code = Invoke-LockedBuild -BuildBat $Fake -BuildArgs @('queue') -Why 'self-test' -TimeoutMinutes 1 -RetrySeconds 0.2 6>&1 | Where-Object { $_ -is [int] }
Assert-That ($Code -eq 0 -and (@(Get-Content $Count).Count -eq 2)) 'a build refused once by another Build.bat is tried again and passes'
Remove-Item $Count -ErrorAction SilentlyContinue
$Code = Invoke-LockedBuild -BuildBat $Fake -BuildArgs @('fail') -Why 'self-test' -TimeoutMinutes 1 -RetrySeconds 0.2 6>&1 | Where-Object { $_ -is [int] }
Assert-That ($Code -eq 6 -and (@(Get-Content $Count).Count -eq 1) -and -not $script:BuildLock) 'a real build failure is returned at once, once, and frees the lock'
Remove-Item $Count, "$Count.seen" -ErrorAction SilentlyContinue
$Code = Invoke-LockedBuild -BuildBat $Fake -BuildArgs @('queue', 'A') -AfterLock { '-MaxParallelActions=4' } -Why 'self-test' -TimeoutMinutes 1 -RetrySeconds 0.2 6>&1 | Where-Object { $_ -is [int] }
Assert-That ((Get-Content "$Count.args" -Raw).Trim() -eq 'queue A -MaxParallelActions=4') 'one extra argument from -AfterLock reaches Build.bat whole (not split into characters)'
Remove-Item $Fake, $Count, "$Count.seen", "$Count.args", $BHolder -ErrorAction SilentlyContinue

# A binary older than the compiled sources is stale (Preflight refuses it); other files do not count.
$Tmp = Join-Path ([IO.Path]::GetTempPath()) "osds-stale-$PID"
New-Item -ItemType Directory -Force (Join-Path $Tmp 'Source\OSDS'), (Join-Path $Tmp 'Binaries\Win64') | Out-Null
$Dll = Join-Path $Tmp 'Binaries\Win64\UnrealEditor-OSDS.dll'
$Cpp = Join-Path $Tmp 'Source\OSDS\A.cpp'
$Doc = Join-Path $Tmp 'Source\OSDS\notes.md'
Set-Content $Cpp 'x'; Set-Content $Dll 'x'; Set-Content $Doc 'x'
(Get-Item $Cpp).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-10)
(Get-Item $Dll).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-5)
(Get-Item $Doc).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-20)
Assert-That (-not (Get-StaleBinary -Root $Tmp).Stale) 'a binary newer than Source is current'
(Get-Item $Doc).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-1)
Assert-That (-not (Get-StaleBinary -Root $Tmp).Stale) 'a newer .md under Source does not make the binary stale'
$Json = Join-Path $Tmp 'Source\OSDS\data.json'; Set-Content $Json 'x'
Assert-That (-not (Get-StaleBinary -Root $Tmp).Stale) 'a newer .json under Source does not make the binary stale'
(Get-Item $Cpp).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-1)
$St = Get-StaleBinary -Root $Tmp
Assert-That ($St.Stale -and $St.Newest -eq $Cpp -and $St.Reason -match 'A\.cpp' -and $St.Reason -match 'UnrealEditor-OSDS\.dll') 'a .cpp newer than the binary makes it stale, and the reason names both'
(Get-Item $Cpp).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-10)
$Build = Join-Path $Tmp 'Source\OSDS\OSDS.Build.cs'; Set-Content $Build 'x'
Assert-That ((Get-StaleBinary -Root $Tmp).Stale) 'a newer .Build.cs makes it stale'
Remove-Item $Build
Remove-Item $Dll
Assert-That ((Get-StaleBinary -Root $Tmp).Stale) 'a missing binary is stale'
Set-Content $Dll 'x'
Remove-Item (Join-Path $Tmp 'Source') -Recurse -Force
$Gone = Get-StaleBinary -Root $Tmp
Assert-That ($Gone.Stale -and $Gone.Reason -match 'cannot read') 'an unreadable Source folder fails closed with a message'
Remove-Item $Tmp -Recurse -Force

# Preflight's window size.
$Native = @(Get-NativeResolution)
$Default = @(Get-TestResolution)
Assert-That ($Default[0] -eq '-ResX=1920' -and $Default[1] -eq '-ResY=1080') 'default window is 1920x1080'
Assert-That ($Default[2] -eq $Native[2]) 'the screen is still named for the review (-OsdsNativeRes)'
Assert-That ($Default -contains '-OsdsWindowRes=1920x1080') 'a visible run is asked for a 1920x1080 window'
Assert-That ((@(Get-TestResolution 'native') -join ' ') -eq ($Native -join ' ')) "'native' is the screen's own size"
Assert-That ((@(Get-TestResolution '1280x720'))[0] -eq '-ResX=1280') 'a chosen size is used'
Assert-That ((@(Get-TestResolution '3440x1440')) -contains '-ForceRes') 'an explicit size is not clamped by the display'
$Threw = $false
try { Get-TestResolution 'huge' | Out-Null } catch { $Threw = $true }
Assert-That $Threw 'a bad size is refused'

# Shipping emits a JSON receipt even when logging is off.
$ReceiptFile = Join-Path ([IO.Path]::GetTempPath()) "osds-preflight-receipt-$PID.json"
try {
    $Started = [datetime]::UtcNow.AddSeconds(-2)
    Set-Content -LiteralPath $ReceiptFile '{"result":"PASS","road":"cooked-drive","timed_frames":12}'
    Assert-That ((Get-ReviewPreflightReceipt $ReceiptFile 'cooked-drive' $Started).result -eq 'PASS') 'reads a fresh packaged Preflight receipt for this drive'
    Assert-That ($null -eq (Get-ReviewPreflightReceipt $ReceiptFile 'different-drive' $Started)) 'rejects a packaged receipt for a different drive'
    (Get-Item -LiteralPath $ReceiptFile).LastWriteTimeUtc = $Started.AddMinutes(-1)
    Assert-That ($null -eq (Get-ReviewPreflightReceipt $ReceiptFile 'cooked-drive' $Started)) 'rejects an old packaged receipt'
    Set-Content -LiteralPath $ReceiptFile '{"result":"PASS","road":"cooked-drive","timed_frames":0}'
    Assert-That ($null -eq (Get-ReviewPreflightReceipt $ReceiptFile 'cooked-drive' $Started)) 'rejects a packaged pass with no frame timings'
    Set-Content -LiteralPath $ReceiptFile '{'
    Assert-That ($null -eq (Get-ReviewPreflightReceipt $ReceiptFile 'cooked-drive' $Started)) 'rejects incomplete packaged telemetry'
} finally {
    Remove-Item -LiteralPath $ReceiptFile -ErrorAction SilentlyContinue
}

# A timing-only review requires a real sample and preserves all non-capture failures.
$Timing = [pscustomobject]@{ result = 'FAIL'; reasons = 'few-frames-0'; frames = 0; timed_frames = 630; frame_p95_ms = 41.5 }
Assert-That ((Get-ReviewTimingReasons $Timing).Count -eq 0) 'a complete capture-free timing run passes its timing check'
$Timing.reasons = 'few-frames-0,slow-frames-p95-85ms,road-gaps-1'
Assert-That (((Get-ReviewTimingReasons $Timing) -join ',') -eq 'slow-frames-p95-85ms,road-gaps-1') 'timing keeps slow frames and road failures'
$Timing.reasons = 'few-frames-0'
$Timing.timed_frames = 99
Assert-That ('insufficient-timed-frames' -in (Get-ReviewTimingReasons $Timing)) 'timing rejects fewer samples than the game uses to judge performance'
$Timing.frames = 2
Assert-That ('unexpected-frame-capture' -in (Get-ReviewTimingReasons $Timing)) 'timing rejects a run with captured frames'
$Timing.frames = 0
$Timing.frame_p95_ms = $null
Assert-That ('invalid-frame-p95' -in (Get-ReviewTimingReasons $Timing)) 'timing rejects an absent frame-time measurement'
$ShortVisual = [pscustomobject]@{ result = 'PASS'; frames = 68; timed_frames = 86; frame_p95_ms = 114.7 }
Assert-That (((Get-ReviewFrameTimingReasons $ShortVisual) -join ',') -eq 'insufficient-timed-frames') 'a short visual capture cannot pass on too few timing samples'
$ShortVisual.timed_frames = 100
Assert-That ((Get-ReviewFrameTimingReasons $ShortVisual).Count -eq 0) 'a visual capture can supply a complete timing sample'

$Start = [pscustomobject]@{ lat = 25.781921; lon = -80.130308 }
$Visual = [pscustomobject]@{ result = 'FAIL'; reasons = 'slow-frames-p95-100ms,hitches-49-over-100ms'; frames = 498
    viewcheck_ran = $true; viewcheck_passed = $true
    timed_frames = 913; frame_p95_ms = 100.1; road = 'ocean-drive'; car = 'nb2001_lowered'; drive_start = $Start; drive_seconds = 60 }
$Gameplay = [pscustomobject]@{ result = 'FAIL'; reasons = 'few-frames-0'; frames = 0
    viewcheck_ran = $false
    timed_frames = 1238; frame_p95_ms = 47.6; hitches_over_100ms = 0; road = $Visual.road; car = $Visual.car; drive_start = $Start; drive_seconds = 60 }
$SettingValues = @{ resolution = '3440x1440'; native = '3440x1440'; preset = 'ultra'; valid_for_sign_off = $true; live_mirrors = $true; mirror_interval = 2 }
$VisualSettings = [pscustomobject]($SettingValues + @{ mode = 'visual' })
$GameplaySettings = [pscustomobject]($SettingValues + @{ mode = 'gameplay' })
$Pair = @{ Visual = $Visual; Timing = $Gameplay; VisualSettings = $VisualSettings; TimingSettings = $GameplaySettings; Road = $Visual.road; Car = $Visual.car }
Assert-That ((Get-PairedPreflightReasons @Pair).Count -eq 0) 'a clean matched gameplay result supplies pacing alongside full-quality pictures'
$Gameplay.viewcheck_ran = $true
Assert-That ('unexpected-timing-viewcheck' -in (Get-PairedPreflightReasons @Pair)) 'the gameplay drive must omit the startup photograph'
$Gameplay.viewcheck_ran = $false
$Visual.reasons += ',road-gaps-1'
Assert-That ('road-gaps-1' -in (Get-PairedPreflightReasons @Pair)) 'recording cannot excuse a visual run with road faults'
$Visual.reasons = 'slow-frames-p95-100ms'
$Gameplay.hitches_over_100ms = 6
Assert-That ('gameplay-hitches-over-limit' -in (Get-PairedPreflightReasons @Pair)) 'the gameplay hitch limit still applies'
$GameplaySettings.mirror_interval = 3
Assert-That ('timing-mirror-settings' -in (Get-PairedPreflightReasons @Pair)) 'gameplay evidence keeps the shipped mirror refresh rate'
$GameplaySettings.resolution = '1920x1080'
Assert-That ('timing-display-mismatch' -in (Get-PairedPreflightReasons @Pair)) 'a smaller timing viewport cannot sign off a native visual run'
$Pair.Timing = $null
Assert-That ('missing-timing-receipt' -in (Get-PairedPreflightReasons @Pair)) 'native Ultra sign-off requires gameplay evidence'

# The scripts use them.
$Pre = Get-Content (Join-Path $PSScriptRoot 'preflight.ps1') -Raw
Assert-That ($Pre -match "\[string\]\`$Resolution = '1920x1080'") 'preflight.ps1 defaults -Resolution to 1920x1080'
Assert-That ($Pre -match 'Get-TestResolution \$Resolution' -and $Pre -notmatch '@\(Get-NativeResolution\)') 'preflight.ps1 uses Get-TestResolution, not the native size'
Assert-That ($Pre -match 'Get-ReviewFrameTimingReasons \$Stats') 'preflight.ps1 checks that the frame sample can support sign-off'
Assert-That ($Pre -match '\$VisualArgs[^\r\n]+if \(\$ShowWindow\) \{ ''-OsdsAsyncPreflight''') 'visible pre-flight uses asynchronous capture'
Assert-That ($Pre -match '\$TimingArgs[^\r\n]+-OsdsPreflightNoFrames[^\r\n]+-OsdsTimingEvidence' -and $Pre -match 'Get-PairedPreflightReasons @Pair') 'native Ultra pre-flight uses a separate gameplay timing drive'
$Launch = Get-Content (Join-Path $PSScriptRoot 'launch-review.ps1') -Raw
Assert-That ($Launch -match 'elseif \(\$ShowWindow\) \{\s*\$GameArgs \+= ''-OsdsAsyncPreflight''') 'visible visual reviews use asynchronous capture and timing-only runs take precedence'
Assert-That ($Launch -match 'Get-ReviewFrameTimingReasons \$Receipt') 'visible reviews also check the frame sample'
$Check = Get-Content (Join-Path $PSScriptRoot 'check.ps1') -Raw
Assert-That ($Check -match 'Test-GpuTestLockHeld' -and $Check -match '-MaxParallelActions=' -and $Check -match 'PriorityClass') 'check.ps1 throttles while a GPU test runs'

# A crashed test run is never a pass.
$Done = 'X: Display: Found 3 automation tests based on ''OSDS''', 'Test Started. Name={A} Path={OSDS.A}', 'Test Completed. Result={Success} Name={A} Path={OSDS.A}',
    'Test Started. Name={B} Path={OSDS.B}', 'Test Completed. Result={Fail} Name={B} Path={OSDS.B}', 'Test Skipped. Name={C} Reason={no GPU} Path={OSDS.C}'
Assert-That ((Get-TestRunBrokenReasons $Done).Count -eq 0) 'a run that finished every test it found is not broken (a failed or skipped test is finished)'
$Crashed = 'X: Display: Found 3 automation tests based on ''OSDS''', 'Test Started. Name={A} Path={OSDS.A}', 'Test Completed. Result={Success} Name={A} Path={OSDS.A}',
    'Test Started. Name={B} Path={OSDS.B}', 'LogWindows: Error: appError called: Assertion failed: Addr < GetData() [File:Array.h] [Line: 2196]', 'LogWindows: Error: === Critical error: ==='
$Why = Get-TestRunBrokenReasons $Crashed
Assert-That (($Why -join '|') -match 'the editor crashed' -and ($Why -join '|') -match 'OSDS\.B started and never finished' -and ($Why -join '|') -match '1 of 3 tests finished') 'a crash mid-run is reported with the test it stopped in and the count'
Assert-That (((Get-TestRunBrokenReasons ($Done | Select-Object -First 3)) -join '|') -match '1 of 3 tests finished') 'a run that stops early without a crash line is broken too'
Assert-That ($Check -match 'Get-TestRunBrokenReasons \$Lines' -and $Check -match 'CHECKS FAILED \(the test run did not finish\)') 'check.ps1 fails a run that did not finish'

if ($Failed -gt 0) { Write-Host "$Failed helper test(s) failed."; exit 1 }
Write-Host 'Script helper tests passed.'
exit 0
