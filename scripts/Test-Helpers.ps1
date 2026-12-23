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
    timed_frames = 1238; frame_p95_ms = 27.6; hitches_over_100ms = 0; road = $Visual.road; car = $Visual.car; drive_start = $Start; drive_seconds = 60 }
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
$Gameplay.hitches_over_100ms = 1
Assert-That ('gameplay-hitches-over-limit' -in (Get-PairedPreflightReasons @Pair)) 'the gameplay hitch limit still applies'
$GameplaySettings.mirror_interval = 3
Assert-That ('timing-mirror-settings' -in (Get-PairedPreflightReasons @Pair)) 'gameplay evidence keeps the shipped mirror refresh rate'
$GameplaySettings.resolution = '1920x1080'
Assert-That ('timing-display-mismatch' -in (Get-PairedPreflightReasons @Pair)) 'a smaller timing viewport cannot sign off a native visual run'
$Pair.Timing = $null
Assert-That ('missing-timing-receipt' -in (Get-PairedPreflightReasons @Pair)) 'native Ultra sign-off requires gameplay evidence'

# The speed gate is one number in the game and in the scripts (issue #264).
$Header = Get-Content (Join-Path $PSScriptRoot '..\Source\OSDS\Public\Gameplay\OsdsPreflight.h') -Raw
Assert-That ($Header -match 'MaxFrameP95Ms = ([\d.]+)f;' -and [double]$Matches[1] -eq 33.3 -and $script:MaxFrameP95Ms -eq 33.3) 'the p95 limit is 33.3 ms in the game and in the scripts'
Assert-That ($Header -match 'MaxHitches = (\d+);' -and [int]$Matches[1] -eq 0 -and $script:MaxHitches -eq 0) 'no frame over 100 ms is allowed in the game and in the scripts'
$Fast = $Pair.Clone(); $Fast.Timing = $Gameplay; $Fast.Timing.reasons = 'few-frames-0'; $Fast.Timing.hitches_over_100ms = 0; $Fast.Timing.frame_p95_ms = 33.4
Assert-That ('gameplay-p95-over-limit' -in (Get-PairedPreflightReasons @Fast)) 'a gameplay drive at 33.4 ms fails even when an older game passed it'
$Fast.Timing.frame_p95_ms = 33.3; $Fast.Timing.hitches_over_100ms = 1
Assert-That ('gameplay-hitches-over-limit' -in (Get-PairedPreflightReasons @Fast) -and 'gameplay-p95-over-limit' -notin (Get-PairedPreflightReasons @Fast)) 'one freeze fails; 33.3 ms itself does not'
$Froze = '{"hitches_in_warmup": 2, "hitch_times": [{"at_s": -1.5, "ms": 120}, {"at_s": 0.4, "ms": 640}]}' | ConvertFrom-Json
Assert-That ((Get-HitchTimeText $Froze) -eq '640 ms at 0.4 s, 120 ms at -1.5 s (2 before drive second 5)') 'freezes are named with their time, longest first'
Assert-That ((Get-HitchTimeText ('{"hitches_over_100ms": 2}' | ConvertFrom-Json)) -eq '') 'a result from before the times has none'
$Loaded = '{"hitches_over_100ms": 0, "loading_hitches": 2, "loading_hitch_times": [{"at_s": -1.3, "ms": 640}, {"at_s": -0.2, "ms": 195}]}' | ConvertFrom-Json
Assert-That ((Get-LoadingFreezeText $Loaded) -eq '2 freezes behind the loading screen (not judged), the longest 640 ms 1.3 s before it went') 'the loading freezes are reported apart'
$Named = '{"hitches_over_100ms": 1, "hitch_times": [{"at_s": 3.5, "ms": 809, "cause": "car texture x3 780 ms"}], "loading_hitches": 1, "loading_hitch_times": [{"at_s": -9.0, "ms": 640, "cause": "tree model 600 ms"}]}' | ConvertFrom-Json
Assert-That ((Get-HitchTimeText $Named) -eq '809 ms at 3.5 s; the longest: car texture x3 780 ms') 'the longest freeze says what it was'
Assert-That ((Get-LoadingFreezeText $Named) -eq '1 freezes behind the loading screen (not judged), the longest 640 ms 9 s before it went: tree model 600 ms') 'so does the longest behind the loading screen'
Assert-That ((Get-LoadingFreezeText $Froze) -eq '' -and (Get-HitchTimeText $Loaded) -eq '') 'loading freezes and freezes in the drive do not mix'

# The photo scans: one list for the package, the pre-flight and the game.
. (Join-Path $PSScriptRoot 'ShippedScans.ps1')
$Layer = Get-Content (Join-Path $PSScriptRoot '..\Source\OSDS\Private\World\OsdsMaterialLayer.cpp') -Raw
$InGame = if ($Layer -match '(?s)AtlasSets\[AtlasCells\] = \{(.*?)\};') { @([regex]::Matches($Matches[1], 'TEXT\("([^"]+)"\)') | ForEach-Object { $_.Groups[1].Value }) } else { @() }
Assert-That ($InGame.Count -eq 12 -and ($InGame -join ',') -eq ($script:ShippedScanSets -join ',')) 'the scripts list the same twelve wall scans as the game'
$ScanDir = Join-Path ([IO.Path]::GetTempPath()) "osds-scans-$PID"
try {
    Assert-That (@(Get-MissingScans $ScanDir).Count -eq 61) 'a checkout without scans misses all 61 files'
    foreach ($Scan in $script:ShippedScans) {
        $To = Join-Path $ScanDir "data\art\cc0\$Scan"
        New-Item -ItemType Directory -Force (Split-Path $To) | Out-Null
        [IO.File]::WriteAllText($To, 'x')
    }
    Assert-That (@(Get-MissingScans $ScanDir).Count -eq 0) 'a full set misses none'
    [IO.File]::WriteAllText($To, '')
    Assert-That (@(Get-MissingScans $ScanDir).Count -eq 1) 'an empty scan file counts as missing'
} finally { Remove-Item $ScanDir -Recurse -Force -ErrorAction SilentlyContinue }
# fetch-cc0.ps1 keeps a download under its own name only when it is whole (no network: the request is a stand-in).
$FetchAst = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'fetch-cc0.ps1'), [ref]$null, [ref]$null)
$SaveFile = $FetchAst.Find({ param($Node) $Node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $Node.Name -eq 'Save-File' }, $true)
$FetchDir = Join-Path ([IO.Path]::GetTempPath()) "osds-fetch-$PID"
& {
    . ([scriptblock]::Create($SaveFile.Extent.Text))
    function Invoke-WebRequest { param($Uri, $UserAgent, [switch]$UseBasicParsing, $OutFile) [IO.File]::WriteAllText($OutFile, 'a server error page') }
    $To = Join-Path $FetchDir 'set\scan.jpg'
    $PageMd5 = [BitConverter]::ToString([Security.Cryptography.MD5]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes('a server error page'))) -replace '-', ''
    try {
        $Threw = $false
        try { Save-File 'https://example.invalid/scan.jpg' $To ('0' * 32) } catch { $Threw = $_ -match 'MD5 mismatch' }
        Assert-That ($Threw -and @(Get-ChildItem (Split-Path $To)).Count -eq 0) 'a download with the wrong MD5 stops the fetch and leaves no file'
        Save-File 'https://example.invalid/scan.jpg' $To $PageMd5.ToLower()
        Assert-That (@(Get-ChildItem (Split-Path $To)).Count -eq 1 -and (Test-Path $To)) 'a download with the right MD5 gets its own name'
    } finally { Remove-Item $FetchDir -Recurse -Force -ErrorAction SilentlyContinue }
}
$Package = Get-Content (Join-Path $PSScriptRoot 'package.ps1') -Raw
Assert-That ($Package.IndexOf('Get-MissingScans') -gt 0 -and $Package.IndexOf('Get-MissingScans') -lt $Package.IndexOf('-run=OsdsBuildWorldMaterials')) 'package.ps1 checks the scans before the materials and the cook'

# A power-capped GPU is flagged and a full-power one is not (issue #141).
. (Join-Path $PSScriptRoot 'GpuPower.ps1')
$PowerLine = '2026/12/21 16:58:57.628, NVIDIA Test, 1.0, {0}, 90.00, {1}, {2}, 2100, 57.00, {3}'
$Full = ConvertFrom-GpuPowerLine ($PowerLine -f '90.00', '88.00', 1300, 97)
$Capped = ConvertFrom-GpuPowerLine ($PowerLine -f '30.00', '28.00', 900, 97)
$Idle = ConvertFrom-GpuPowerLine ($PowerLine -f '90.00', '25.00', 1080, 0)
$NoLimit = ConvertFrom-GpuPowerLine ($PowerLine -f '[N/A]', '25.00', 1080, 0)
$SlowClock = ConvertFrom-GpuPowerLine ($PowerLine -f '90.00', '28.00', 900, 97)
Assert-That ($Full.enforced_limit_w -eq 90 -and $Full.clock_mhz -eq 1300 -and $null -eq $NoLimit.enforced_limit_w) 'an nvidia-smi line is read, and [N/A] is no number'
Assert-That ($null -eq (ConvertFrom-GpuPowerLine 'No devices were found')) 'another line is not a sample'
Assert-That ((Get-GpuPowerSummary $Idle $Idle @($Full, $Full, $Full)).verdict -eq 'full') 'a run at 90 W is full power'
Assert-That ((Get-GpuPowerSummary $Capped $Capped @($Capped, $Capped, $Capped)).verdict -eq 'power-capped') 'a run at 30 W is power-capped'
Assert-That ((Get-GpuPowerSummary $Idle $Idle @($Full, $Capped, $Full)).enforced_limit_lowest_w -eq 30) 'a limit that drops in the middle of a run is seen'
Assert-That ((Get-GpuPowerSummary $Idle $Idle @($SlowClock, $SlowClock, $SlowClock)).verdict -eq 'power-capped') 'low clocks under load flag the run when the limit looks normal'
Assert-That ((Get-GpuPowerSummary $Idle $Idle @($Idle, $Idle, $Idle)).verdict -eq 'full') 'low clocks of an idle GPU are not a cap'
Assert-That ((Get-GpuPowerSummary $Idle $Idle @() $true).verdict -eq 'power-capped') 'a run on battery is flagged'
Assert-That ((Get-GpuPowerSummary $null $null).verdict -eq 'unknown' -and (Get-GpuPowerSummary $NoLimit $NoLimit).verdict -eq 'unknown') 'no reading is unknown, never full'
$NoDefault = ConvertFrom-GpuPowerLine '2026/12/21 16:58:57.628, NVIDIA Test, 1.0, 30.00, [N/A], 28.00, 1300, 2100, 57.00, 97'
$Unproven = Get-GpuPowerSummary $NoDefault $NoDefault @($NoDefault, $NoDefault, $NoDefault)
Assert-That ($Unproven.verdict -eq 'unknown' -and $Unproven.why -match 'default limit') 'a limit with no default to compare it with is unknown'
$Unproven = Get-GpuPowerSummary $Idle $Idle @()
Assert-That ($Unproven.verdict -eq 'unknown' -and $Unproven.why -match 'only 0 samples') 'two good readings with no samples during the run are unknown'
Assert-That ((Get-GpuPowerSummary $Idle $Idle @($Full, $Full)).verdict -eq 'unknown' -and (Get-GpuPowerSummary $Idle $Idle @($Full, $Capped)).verdict -eq 'power-capped') 'two samples prove no full power, but one capped sample is a cap'
Assert-That ((Get-GpuPowerText (Get-GpuPowerSummary $Capped $Capped)) -match '30 W at the start.*POWER-CAPPED, speed not comparable') 'the report line names the limit and the flag'
foreach ($Name in 'preflight', 'framecheck', 'launch-review', 'realism') {
    $Text = Get-Content (Join-Path $PSScriptRoot "$Name.ps1") -Raw
    Assert-That ($Text -match 'Start-GpuPowerLog' -and $Text -match 'finally \{ \$Power = Stop-GpuPowerLog \$PowerLog; Exit-EditorLock \}') "$Name.ps1 saves the GPU power limit"
}

# A drive held back by the screen is flagged (2026-12-21: 32 Hz over Remote Desktop, every drive read 31.25 ms).
. (Join-Path $PSScriptRoot 'ScreenInfo.ps1')
$Rdp = [pscustomobject]@{ name = 'Remote'; refresh_hz = 32; width = 1920; height = 1080; remote = $true }
$Desk = [pscustomobject]@{ name = 'Panel'; refresh_hz = 60; width = 1920; height = 1080; remote = $false }
$NoHz = [pscustomobject]@{ name = $null; refresh_hz = $null; width = $null; height = $null; remote = $null }
$Pace = { param($P50, $Wait, $Cap) [pscustomobject]@{ frame_p50_ms = $P50; vsync = $Wait; max_fps = $Cap } }
Assert-That ((Get-ScreenVerdict $Rdp $Rdp (& $Pace 31.25 $true 60)).verdict -eq 'limited') 'a drive that waits for a 32 Hz screen is limited by it'
Assert-That ((Get-ScreenVerdict $Rdp $Rdp (& $Pace 62.4 $true 0)).verdict -eq 'limited') 'two refreshes a frame are the screen too'
Assert-That ((Get-ScreenVerdict $Rdp $Rdp (& $Pace 24.0 $false 0)).verdict -eq 'free') 'a drive faster than the screen, with no wait and no cap, is free'
Assert-That ((Get-ScreenVerdict $Rdp $Rdp (& $Pace 31.3 $false 0)).verdict -eq 'unknown') 'one refresh a frame with the wait off proves nothing'
Assert-That ((Get-ScreenVerdict $Desk $Rdp (& $Pace 31.25 $true 0)).verdict -eq 'limited') 'a screen that changed during the drive is seen'
Assert-That ((Get-ScreenVerdict $Desk $Desk (& $Pace 16.7 $false 60)).verdict -eq 'limited' -and (Get-ScreenVerdict $Desk $Desk (& $Pace 21.0 $false 60)).verdict -eq 'free') 'the frame cap limits only a game that reaches it'
Assert-That ((Get-ScreenVerdict $Rdp $Rdp $null).verdict -eq 'unknown' -and (Get-ScreenVerdict $Rdp $Rdp ([pscustomobject]@{ frame_p95_ms = 31.3 })).verdict -eq 'unknown') 'a game that does not say its wait and cap is unknown, never free'
Assert-That ((Get-ScreenVerdict $NoHz $NoHz (& $Pace 31.25 $true 0)).verdict -eq 'unknown') 'a wait for a screen of unknown rate is unknown'
$Text = Get-ScreenText (Get-ScreenVerdict $Rdp $Rdp (& $Pace 31.25 $true 60))
Assert-That ($Text -match 'Remote, 32 Hz, REMOTE SESSION' -and $Text -match 'LIMITED BY THE SCREEN.*not comparable') 'the report line names the screen, its rate, the remote session and the limit'
Assert-That ($TimedDriveArgs -contains '-DPCVars=osds.VSync=0,osds.FrameCap=0') 'a timed drive has no wait and no cap'
foreach ($Name in 'preflight', 'launch-review') {
    $Text = Get-Content (Join-Path $PSScriptRoot "$Name.ps1") -Raw
    $Args0 = $Text.IndexOf('+ $TimedDriveArgs'); if ($Args0 -lt 0) { $Args0 = $Text.IndexOf('+= $TimedDriveArgs') }
    $Extra = $Text.IndexOf('+= @($ExtraArgs)'); if ($Extra -lt 0) { $Extra = $Text.IndexOf('+ $ExtraArgs +') }
    Assert-That ($Args0 -gt 0 -and $Extra -gt $Args0) "$Name.ps1 drives with no wait and no cap, and -ExtraArgs can still change it"
    Assert-That ($Text -match 'Get-ScreenInfo' -and $Text -match 'Save-ScreenVerdict' -and $Text -match 'Get-ScreenText') "$Name.ps1 writes the screen in its report"
}
Assert-That ((Get-Content (Join-Path $PSScriptRoot 'launch-review.ps1') -Raw) -notmatch 'Write-Host[^\n]*; views =') 'launch-review.ps1 -TimingOnly keeps the views in timing.json and ends with its own result'

# check.ps1 shows every error of a failed test, not the first three.
$ManyErrors = @('Test Completed. Result={Fail} Name={A} Path={OSDS.A}') + @(1..7 | ForEach-Object { "LogAutomationController: Error: track $_" }) +
    @('Test Completed. Result={Success} Name={B} Path={OSDS.B}', 'LogAutomationController: Error: not of a failed test', 'Test Completed. Result={Skipped} Name={C} Path={OSDS.C}')
$Read = Read-TestResults $ManyErrors
Assert-That ($Read.Results.Count -eq 3 -and $Read.Failures.Count -eq 1 -and $Read.Failures[0].Errors.Count -eq 7 -and $Read.Failures[0].Errors[6] -eq 'track 7') 'all seven errors of a failed test are kept'
Assert-That ((Get-Content (Join-Path $PSScriptRoot 'check.ps1') -Raw) -match 'foreach \(\$E in \$F\.Errors\)') 'check.ps1 prints them all'

# A bench can run with a switch at another value (check.ps1 -CVars).
Assert-That ((Get-TestExecCmds 'OSDS.A') -eq 'Automation RunTests OSDS.A;Quit') 'without -CVars the tests run as before'
Assert-That ((Get-TestExecCmds 'OSDS.A' 'fast' 'osds.X=0,osds.Y.Z=-1.5') -eq 'osds.X 0, osds.Y.Z -1.5, Automation SetTagFilter NOT Slow;RunTests OSDS.A;Quit') '-CVars are set before the tests start'

# Each dial is judged over its own samples (issue #275): few steady-rpm samples must not hide a dead tachometer.
. (Join-Path $PSScriptRoot 'ReleaseReport.ps1')
$Dial = @{ speed_unit = 'mph'; samples = 262; speed_samples = 262; speed_wrong_samples = 0; rpm_samples = 200; rpm_wrong_samples = 4; wheelspin_samples = 60 }
function Get-DialVerdict([hashtable]$With) { $D = $Dial.Clone(); foreach ($K in $With.Keys) { $D[$K] = $With[$K] }; return (Get-GaugeVerdict ([pscustomobject]$D)) }
Assert-That ((Get-DialVerdict @{}).Verdict -eq 'PASS') 'two good dials pass'
Assert-That ((Get-DialVerdict @{ rpm_samples = 40; rpm_wrong_samples = 25 }).Verdict -eq 'FAIL') 'a tachometer wrong in 25 of 40 samples fails beside 262 good speed samples'
Assert-That ((Get-DialVerdict @{ rpm_samples = 25; rpm_wrong_samples = 25 }).Verdict -eq 'TODO') 'a tachometer with 25 samples is left to the reviewer, never a pass'
Assert-That ((Get-DialVerdict @{ rpm_samples = 0; rpm_wrong_samples = 0 }).Verdict -eq 'TODO') 'a tachometer that was never checked is not a pass'
Assert-That ((Get-DialVerdict @{ speed_wrong_samples = 20 }).Verdict -eq 'FAIL') 'a speedometer wrong in 20 of 262 samples fails'
Assert-That ((Get-DialVerdict @{ speed_unit = 'none'; speed_samples = 0 }).Verdict -eq 'TODO') 'a car without a live speedometer needle is left to the reviewer'
$NoTach = @{ has_speed_dial = $true; has_rpm_dial = $false; rpm_samples = 0; rpm_wrong_samples = 0 }
$NoTachVerdict = Get-DialVerdict $NoTach
Assert-That ($NoTachVerdict.Verdict -eq 'PASS' -and $NoTachVerdict.Rpm -eq 'N/A' -and $NoTachVerdict.Text -match 'no tachometer in this car') 'a car with no tachometer is judged by its speedometer'
Assert-That ((Get-DialVerdict ($NoTach + @{ speed_wrong_samples = 20 })).Verdict -eq 'FAIL') 'and still fails when that is wrong'
Assert-That ((Get-DialVerdict @{ has_speed_dial = $true; has_rpm_dial = $true; rpm_samples = 0; rpm_wrong_samples = 0 }).Verdict -eq 'TODO') 'a car with a tachometer that was never checked stays open'
Assert-That ((Get-DialVerdict @{ has_speed_dial = $false; has_rpm_dial = $true; speed_unit = 'none'; speed_samples = 0 }).Verdict -eq 'PASS') 'a stock car with no speedometer is judged by its tachometer'
Assert-That ((Get-DialVerdict @{ has_speed_dial = $false; has_rpm_dial = $false; speed_unit = 'none'; speed_samples = 0; rpm_samples = 0 }).Verdict -eq 'TODO') 'a car with neither dial is not a pass'
$OldReceipt = [pscustomobject]@{ speed_unit = 'mph'; samples = 262; speed_wrong_samples = 0; rpm_wrong_samples = 240 }
Assert-That ((Get-GaugeVerdict $OldReceipt).Verdict -eq 'FAIL') 'an older receipt without counts per dial is judged over all its samples'
$SheetDir = Join-Path ([IO.Path]::GetTempPath()) "osds-gauge-sheet-$PID"
try {
    New-Item -ItemType Directory -Force $SheetDir | Out-Null
    $D = $Dial.Clone(); $D.rpm_samples = 25; $D.rpm_wrong_samples = 25
    @{ gauges = $D; steering = @{}; events = @() } | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $SheetDir 'review.json')
    Write-ReviewSheet -RunDir $SheetDir -Kind 'launch' -Title 'test' -Result 'PASS' -Reasons '' -Evidence @{ Crashed = $false; Hung = $false; CrashDirs = @() }
    $Row = @(Get-Content (Join-Path $SheetDir 'review.md') | Where-Object { $_ -match 'rpm wrong in 25 of 25' -and $_ -match '^\|' })
    Assert-That ($Row.Count -eq 1 -and $Row[0] -match '\| TODO \|') 'the review sheet shows the count and leaves the gauges open'
} finally { Remove-Item $SheetDir -Recurse -Force -ErrorAction SilentlyContinue }

# The release test's verdict follows each place's own FAIL (issue #264).
$ReleaseDir = Join-Path ([IO.Path]::GetTempPath()) "osds-release-$PID-abc1234"
function New-ReleasePlace([string]$Folder, [string]$Result, [string]$Reasons, [double]$P95 = 25, $Power = (Get-GpuPowerSummary $Idle $Idle @($Full, $Full, $Full))) {
    $Dir = Join-Path $ReleaseDir $Folder
    New-Item -ItemType Directory -Force $Dir, (Join-Path $ReleaseDir 'teams') | Out-Null
    '[2026.12.21-10.00.00:000][  0]LogOSDS: Display: REVIEW SETTINGS preset=ultra resolution=1920x1080 screen_pct=75 valid=yes' | Set-Content -Encoding utf8 (Join-Path $Dir 'game.log')
    @{ result = $Result; reasons = $Reasons; car = 'nb1999'; frame_p95_ms = $P95; hitches_over_100ms = 0; frames_over_50ms = 0 } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $Dir 'preflight.json')
    if ($Power) { $Power | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $Dir 'gpu-power.json') }
    return [pscustomobject]@{ Plan = [pscustomobject]@{ Name = $Folder; Car = 'nb1999' }; Dir = $Dir; Minutes = 1; FromUtc = $null; ToUtc = $null }
}
function New-ReleaseCase([string]$Case, $Place) { return [pscustomobject]@{ Def = [pscustomobject]@{ Case = $Case; Name = $Place.Plan.Name }; Dir = $Place.Dir; Ran = $true; Reason = ''; Minutes = 1 } }
function Get-CaseSummary([object[]]$Cases) {
    Write-ReleaseReports -RunDir $ReleaseDir -Rows @() -Commit 'abc1234' -Seed 1 -PadResult 'NOT RUN' -PadDir '' -Cases $Cases -Minutes 1
    return (Get-Content (Join-Path $ReleaseDir 'summary.md') -Raw)
}
function Get-ReleaseSummary($Row) {
    Write-ReleaseReports -RunDir $ReleaseDir -Rows @($Row) -Commit 'abc1234' -Seed 1 -PadResult 'NOT RUN' -PadDir '' -Minutes 1
    return (Get-Content (Join-Path $ReleaseDir 'summary.md') -Raw)
}
try {
    Assert-That ((Get-ReleaseSummary (New-ReleasePlace 'good' 'PASS' 'ok')) -match 'Verdict: \*\*PASS\*\*') 'a good place passes the release test'
    $Sum = Get-ReleaseSummary (New-ReleasePlace 'noscans' 'FAIL' 'missing-scans-61,scans-not-loaded-12')
    Assert-That ($Sum -match 'Verdict: \*\*FAIL\*\*' -and (Get-Content (Join-Path $ReleaseDir 'teams\picture.md') -Raw) -match '\| P1 \| noscans \|.*missing-scans-61') 'missing photo scans fail the release test, as a picture finding'
    $Sum = Get-ReleaseSummary (New-ReleasePlace 'newreason' 'FAIL' 'some-new-reason-3')
    Assert-That ($Sum -match 'Verdict: \*\*FAIL\*\*' -and (Get-Content (Join-Path $ReleaseDir 'teams\release.md') -Raw) -match '\| P1 \| newreason \|.*some-new-reason-3') 'a reason that no team knows fails the release test too'
    $Sum = Get-CaseSummary @(New-ReleaseCase 'cooked-drive' (New-ReleasePlace 'cooked-dragon' 'FAIL' 'missing-scans-3'))
    Assert-That ($Sum -match 'Verdict: \*\*FAIL\*\*' -and (Get-Content (Join-Path $ReleaseDir 'teams\release.md') -Raw) -notmatch 'drive judge says') 'a cooked package without its photo scans fails the release test, once'
    $Sum = Get-CaseSummary @(New-ReleaseCase 'cooked-drive' (New-ReleasePlace 'cooked-dragon' 'FAIL' 'slow-frames-p95-60.0ms,left-the-road-9.0s'))
    Assert-That ($Sum -match 'Verdict: \*\*FAIL\*\*' -and (Get-Content (Join-Path $ReleaseDir 'teams\release.md') -Raw) -match '\| P1 \| cooked-dragon \|.*left-the-road-9\.0s') 'a cooked drive the judge fails for another reason fails the release test'
    Assert-That ((Get-CaseSummary @(New-ReleaseCase 'cooked-drive' (New-ReleasePlace 'cooked-dragon' 'PASS' 'ok'))) -match 'Verdict: \*\*PASS\*\*') 'a good cooked drive passes'
    # Every case that drives reports missing scans, not only the places and the cooked drive.
    foreach ($Kind in 'standstill', 'speed', 'fallback', 'eye', 'eyeoff') {
        [void](Get-CaseSummary @(New-ReleaseCase $Kind (New-ReleasePlace "scans-$Kind" 'FAIL' 'missing-scans-61,scans-not-loaded-12')))
        $Picture = Get-Content (Join-Path $ReleaseDir 'teams\picture.md') -Raw
        Assert-That (([regex]::Matches($Picture, "\| P1 \| scans-$Kind \|.*missing-scans-61")).Count -eq 1 -and $Picture -match '## Verdict\s+FAIL') "the $Kind case reports missing photo scans"
    }
    # A dial with too few samples is said in the verdicts; a car without that dial is not (issue #275).
    $Place = New-ReleasePlace 'fewrpm' 'PASS' 'ok'
    New-Item -ItemType Directory -Force (Join-Path $Place.Dir 'cockpit') | Out-Null
    @{ result = 'PASS'; reasons = 'ok' } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $Place.Dir 'cockpit\cockpit.json')
    $D = $Dial.Clone(); $D.rpm_samples = 25; $D.rpm_wrong_samples = 25
    @{ gauges = $D; steering = @{}; events = @() } | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $Place.Dir 'review.json')
    $Sum = Get-ReleaseSummary $Place
    Assert-That ($Sum -match 'Verdict: \*\*PASS\*\* \(gauges NOT JUDGED at fewrpm\)' -and $Sum -match 'teams/cockpit\.md\): PASS, gauges NOT JUDGED at fewrpm' -and $Sum -match '\| PASS, gauges NOT JUDGED \|') 'a tachometer wrong in 25 of 25 samples is no plain PASS in the summary'
    Assert-That ((Get-Content (Join-Path $ReleaseDir 'teams\cockpit.md') -Raw) -match '## Verdict\s+PASS \(gauges NOT JUDGED at fewrpm:') 'nor in the cockpit report'
    $D.has_rpm_dial = $false; $D.rpm_samples = 0; $D.rpm_wrong_samples = 0
    @{ gauges = $D; steering = @{}; events = @() } | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $Place.Dir 'review.json')
    Assert-That ((Get-ReleaseSummary $Place) -notmatch 'NOT JUDGED') 'a car with no tachometer leaves nothing open'
    [void](Get-ReleaseSummary (New-ReleasePlace 'slow' 'FAIL' 'slow-frames-p95-41.0ms' 41))
    Assert-That ((Get-Content (Join-Path $ReleaseDir 'teams\release.md') -Raw) -notmatch 'drive judge says') 'a reason that a team owns is not reported twice'
    # A power-capped GPU is named beside the frame times, and changes no verdict (issues #141 and #264).
    Assert-That ((Get-Content (Join-Path $ReleaseDir 'summary.md') -Raw) -match 'GPU power \(gpu-power\.json\): full in all 1 launches' -and (Get-Content (Join-Path $ReleaseDir 'teams\picture.md') -Raw) -notmatch 'NOT COMPARABLE') 'a run at full power is comparable'
    $Sum = Get-ReleaseSummary (New-ReleasePlace 'capped' 'FAIL' 'slow-frames-p95-60.0ms' 60 (Get-GpuPowerSummary $Capped $Capped @($Capped, $Capped, $Capped)))
    $Picture = Get-Content (Join-Path $ReleaseDir 'teams\picture.md') -Raw
    Assert-That ($Sum -match '- capped: GPU limit 30 W.*POWER-CAPPED' -and $Sum -match '\| 60 \(NOT COMPARABLE\) \|' -and $Sum -match 'Verdict: \*\*FAIL\*\*') 'the summary names a power-capped place and keeps its FAIL'
    Assert-That ($Picture -match '\| capped \| frame p95[^\r\n]*\| FAIL, NOT COMPARABLE \|' -and $Picture -match '\| capped \| GPU power \|[^\r\n]*30 W') 'the picture report marks its frame row'
    $Sum = Get-ReleaseSummary (New-ReleasePlace 'norecord' 'PASS' 'ok' 25 $null)
    Assert-That ($Sum -match '- norecord: GPU power limit not recorded' -and $Sum -match 'Verdict: \*\*PASS\*\*') 'a place without a power record is not comparable'
    # The eye row compares two launches: either one without full power marks it, once.
    foreach ($Which in 'off', 'on', 'both') {
        $Cap = Get-GpuPowerSummary $Capped $Capped @($Capped, $Capped, $Capped)
        $OnPlace = if ($Which -eq 'off') { New-ReleasePlace 'eye-on' 'PASS' 'ok' 25 } else { New-ReleasePlace 'eye-on' 'PASS' 'ok' 25 $Cap }
        $OffPlace = if ($Which -eq 'on') { New-ReleasePlace 'eye-off' 'PASS' 'ok' 40 } else { New-ReleasePlace 'eye-off' 'PASS' 'ok' 40 $Cap }
        [void](Get-CaseSummary @((New-ReleaseCase 'eyeoff' $OffPlace), (New-ReleaseCase 'eye' $OnPlace)))
        Assert-That ((Get-Content (Join-Path $ReleaseDir 'teams\ai.md') -Raw) -match '\| eye-on \| frame p95 eye on - off[^\r\n]*\| ok, NOT COMPARABLE \|') "the eye row is not comparable with a power cap on: $Which"
    }
    # The rebuilt report states the gate's own limits, and judges each rerun by them.
    Get-ChildItem $ReleaseDir -Directory | Where-Object { $_.Name -ne 'teams' } | Remove-Item -Recurse -Force
    [void](New-ReleasePlace 'busy' 'PASS' 'ok' 48); [void](New-ReleasePlace 'busy-rerun' 'FAIL' 'slow-frames-p95-42.0ms' 42)
    [void](New-ReleasePlace 'calm' 'PASS' 'ok' 48); [void](New-ReleasePlace 'calm-rerun' 'PASS' 'ok' 30)
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'rebuild-release-report.ps1') $ReleaseDir | Out-Null
    foreach ($Page in 'summary.md', 'teams\picture.md') {
        $Text = Get-Content (Join-Path $ReleaseDir $Page) -Raw
        Assert-That ($Text -match 'Limits: frame p95 33\.3 ms, frames over 100 ms 0;' -and $Text -notmatch 'p95 50 ms') "$Page of a rebuilt report names the 33.3 ms limit"
        Assert-That ($Text -match '\| busy \|[^\r\n]*\| 42 \| 0 / 0 \| FAIL' -and $Text -match '\| calm \|[^\r\n]*\| 30 \| 0 / 0 \| ok') "$Page fails a rerun at 42 ms and passes one at 30 ms"
    }
    Assert-That ((Get-Content (Join-Path $PSScriptRoot 'ReleaseReport.ps1') -Raw) -notmatch '33\.3') 'ReleaseReport.ps1 types no limit of its own'
} finally { Remove-Item $ReleaseDir -Recurse -Force -ErrorAction SilentlyContinue }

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

# Player mode (issue #285): saved live answers, no switched-off ground, each view timed by itself.
$LocalWas = $env:LOCALAPPDATA
$env:LOCALAPPDATA = Join-Path ([IO.Path]::GetTempPath()) "osds player mode $PID"
try {
    $Record = Get-PlayerModeArgs -Record; $Replay = Get-PlayerModeArgs -Set 'v43'
    $AnswerRoot = Join-Path $env:LOCALAPPDATA 'OSDS\live-answers'
    Assert-That (($Record -join ' ') -eq "-OsdsPlayerViews -OsdsLiveRecord=`"$AnswerRoot\default`"") 'the recorded drive saves the missing live answers, in a folder with a space too'
    Assert-That (($Replay -join ' ') -eq "-OsdsPlayerViews -OsdsLiveReplay=`"$AnswerRoot\v43`"" -and (Test-Path "$AnswerRoot\v43")) 'the timed drive only replays them'
    $Threw = $false; try { Get-PlayerModeArgs -Set '..\x' } catch { $Threw = $true }
    Assert-That $Threw 'a set name cannot leave the folder'
    $AnswerLog = Join-Path $env:LOCALAPPDATA 'game.log'
    'LogOsdsLive: Display: LIVEANSWERS missing air at 1.00000,2.00000', 'LogOsdsLive: Display: LIVEANSWERS done: 7 used, 0 new, missing air',
        'LogOsdsLive: Display: LIVEANSWERS have weather after 1.2 s' | Set-Content $AnswerLog
    Assert-That (((Get-MissingLiveAnswers $AnswerLog) -join ',') -eq 'air') 'a missing live answer is read from the log'
    function New-Views([double]$Far, [double]$High, [int]$Seat = 300) { return @(
            [pscustomobject]@{ name = 'far'; timed_frames = 600; frame_p95_ms = $Far; hitches_over_100ms = 0 }
            [pscustomobject]@{ name = 'high'; timed_frames = 700; frame_p95_ms = $High; hitches_over_100ms = 0 }
            [pscustomobject]@{ name = 'seat'; timed_frames = $Seat; frame_p95_ms = 25; hitches_over_100ms = 0 }) }
    $Seen = [pscustomobject]@{ result = 'FAIL'; reasons = 'slow-frames-p95-80.0ms,slow-frames-high-p95-90.0ms,hitches-3-over-100ms,view-seat-timed-only-60-frames'; views = (New-Views 80 90 60) }
    $Timed = [pscustomobject]@{ result = 'FAIL'; reasons = 'few-frames-0'; frames = 0; timed_frames = 1600; frame_p95_ms = 30; views = (New-Views 28 31) }
    Assert-That (@(Get-PlayerDriveReasons -Visual $Seen -Timing $Timed -TimingLog $AnswerLog).Count -eq 0) 'what recording costs does not fail a drive that is fast without it; missing air is only told'
    $Timed.views = New-Views 28 41
    Assert-That ((@(Get-PlayerDriveReasons -Visual $Seen -Timing $Timed) -join ',') -eq 'timing-slow-frames-high-p95-41ms') 'a slow high view fails the drive although the whole drive is fast'
    $Timed.reasons = 'few-frames-0,slow-frames-high-p95-41.0ms'
    Assert-That (@(Get-PlayerDriveReasons -Visual $Seen -Timing $Timed).Count -eq 1) 'and is named once'
    $Timed.reasons = 'few-frames-0'; $Timed.views = @(New-Views 28 31 | Select-Object -First 1)
    Assert-That (((Get-PlayerDriveReasons -Visual $Seen -Timing $Timed) -join ',') -eq 'timing-no-view-high,timing-no-view-seat') 'a game that did not change the view cannot pass'
    $Timed.views = New-Views 28 31; $Seen.reasons += ',road-gaps-1'
    'LogOsdsLive: Display: LIVEANSWERS missing weather at 1.00000,2.00000' | Set-Content $AnswerLog
    Assert-That (((Get-PlayerDriveReasons -Visual $Seen -Timing $Timed -TimingLog $AnswerLog) -join ',') -eq 'road-gaps-1,live-weather-not-saved') 'road faults and a sky that was not saved still fail it'
    # The recorded drive whose weather service did not answer: no 'missing' line, and no 'have' line either.
    'LogOsdsLive: Display: Live weather: no connection', 'LogOsdsLive: Display: LIVEANSWERS have air after 2.0 s' | Set-Content $AnswerLog
    Assert-That (((Get-PlayerPictureReasons $Seen $AnswerLog) -join ',') -eq 'live-weather-not-answered') 'pictures under a default sky are not what a player sees'
    $Seen.reasons = 'ok'; $Seen.result = 'PASS'
    Assert-That (((Get-PlayerDriveReasons -Visual $Seen -Timing $Timed -VisualLog $AnswerLog) -join ',') -eq 'visual-live-weather-not-answered') 'and fail the recorded drive of a pre-flight'
    'LogOsdsLive: Display: LIVEANSWERS have weather after 1.2 s' | Set-Content $AnswerLog
    Assert-That (@(Get-PlayerPictureReasons $Seen $AnswerLog).Count -eq 0) 'live weather that came, new or saved, is right'
    $Seen.views = @($Seen.views | Select-Object -First 2)
    Assert-That (((Get-PlayerPictureReasons $Seen $AnswerLog) -join ',') -eq 'no-view-seat') 'a view that was never shown is named'
    Assert-That (@(Get-LiveWeatherReasons (Join-Path $env:LOCALAPPDATA 'no.log')).Count -eq 0) 'a packaged game without a log is not called wrong'
    Assert-That ((Get-PlayerViewText $Timed) -eq 'far 28 ms / 0, high 31 ms / 0, seat 25 ms / 0') 'the report shows each view'
} finally {
    Remove-Item $env:LOCALAPPDATA -Recurse -Force -ErrorAction SilentlyContinue
    $env:LOCALAPPDATA = $LocalWas
}
foreach ($Text in $Pre, $Launch) {
    Assert-That ($Text -match '\$PlayerMode[^\r\n]+\$Seconds -lt 25[^\r\n]+exit 2') 'player mode asks for 25 seconds or more'
    Assert-That ($Text -match 'if \(-not \$PlayerMode\) \{[^}]*''-OsdsNoNeural''' -and $Text -match 'Get-PlayerModeArgs -Record') 'player mode keeps the sharpened ground and records the live answers'
}
Assert-That ($Pre -match '-VisualLog \(Join-Path \$Out' -and $Launch -match 'Get-PlayerPictureReasons \$Receipt \$Log') 'both scripts check the sky of the recorded drive'
Assert-That ($Pre -match '\$TimingArgs[^\r\n]+Get-PlayerModeArgs -Set \$LiveSet') 'the timed drive never reads a live service'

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

# The map cache of a test run: up to 20 GB, and the disk keeps 15 GB free.
Assert-That ((Get-TestMapCacheGB -FreeGB 96 -HeldGB 2) -eq 20) 'a roomy disk: 20 GB of map cache'
Assert-That ((Get-TestMapCacheGB -FreeGB 24.9 -HeldGB 2) -eq 11) 'a smaller disk: what leaves 15 GB free'
Assert-That ((Get-TestMapCacheGB -FreeGB 16 -HeldGB 19) -eq 20) 'what the cache holds already is not thrown out on a disk with room'
Assert-That ((Get-TestMapCacheGB -FreeGB 12 -HeldGB 10) -eq 7) 'a full disk: the cache shrinks to give 15 GB back'
Assert-That ((Get-TestMapCacheGB -FreeGB 3 -HeldGB 2) -eq 1) 'never under the 1 GB the helper takes'
$OldCacheGB = $env:OSDS_MAP_CACHE_GB
try {
    $env:OSDS_MAP_CACHE_GB = '7'
    Set-TestMapCache
    Clear-TestMapCache
    Assert-That ($env:OSDS_MAP_CACHE_GB -eq '7') 'a cache size the caller set stays'
    $env:OSDS_MAP_CACHE_GB = ''
    Set-TestMapCache -Folder (Join-Path $env:TEMP "osds-no-cache-$PID")
    Assert-That ([int]$env:OSDS_MAP_CACHE_GB -ge 1 -and [int]$env:OSDS_MAP_CACHE_GB -le 20) 'else a test run gets one'
    Clear-TestMapCache
    Assert-That (-not $env:OSDS_MAP_CACHE_GB) 'and leaves none behind for a game started later'
}
finally { $env:OSDS_MAP_CACHE_GB = $OldCacheGB }
$LockText = Get-Content (Join-Path $PSScriptRoot 'EditorLock.ps1') -Raw
Assert-That ([regex]::Matches($LockText, 'Set-TestMapCache\r?\n\s+return \$true').Count -eq 2) 'the editor lock and the test slot both size the map cache'

# The legal notices say the same in the game, the README, the installer and on the website (issue #267).
$Repo = Split-Path $PSScriptRoot -Parent
function Get-FlatText([string]$Path) { return ((Get-Content (Join-Path $Repo $Path) -Raw -Encoding utf8) -replace '\s+', ' ') }
$LegalHeader = Get-FlatText 'Source\OSDS\Public\Gameplay\OsdsLegal.h'
foreach ($Notice in 'NotAffiliated', 'Safety', 'Privacy') {
    $Found = $LegalHeader -match ($Notice + ' = TEXT\("([^"]+)"\)')
    Assert-That $Found "OsdsLegal.h has the $Notice notice"
    if (-not $Found) { continue }
    $Words = $Matches[1]
    foreach ($Place in 'README.md', 'docs\index.html', 'packaging\windows\end-user-terms.txt') {
        Assert-That ((Get-FlatText $Place).Contains($Words)) "$Place has the same $Notice notice as the game"
    }
}
Assert-That ((Get-FlatText 'packaging\windows\osds.iss') -match 'LicenseFile=end-user-terms\.txt') 'the installer shows the end-user terms, not only the MIT text'

# Every data folder is in data\LICENSES.md, so none looks MIT by mistake.
$DataLicences = Get-FlatText 'data\LICENSES.md'
$Folders = @(git -C $Repo ls-files -- data | ForEach-Object { $Parts = $_ -split '/'; if ($Parts.Count -gt 2) { "data/$($Parts[1])/" } } | Sort-Object -Unique)
Assert-That ($Folders.Count -gt 15) "the data folders were found ($($Folders.Count))"
foreach ($Folder in $Folders) { Assert-That ($DataLicences.Contains($Folder)) "data\LICENSES.md lists $Folder" }
# What a folder's own row does not cover: the shipped photo scans (not in git), the aerial photographs and the map cut-outs for tests.
foreach ($Folder in 'data/art/cc0/', 'data/tiles/aerial/', 'lab/fixtures/') { Assert-That ($DataLicences.Contains($Folder)) "data\LICENSES.md lists $Folder" }
foreach ($Page in 'LICENSE', 'README.md', 'docs\data-sources.md', 'docs\reference\data-sources.md') { Assert-That ((Get-FlatText $Page).Contains('data/LICENSES.md')) "$Page points to data/LICENSES.md" }

# The package credits each model with its maker, licence and page.
. (Join-Path $PSScriptRoot 'ShippedModels.ps1')
$ModelCredits = @(Get-ModelCredits (Get-Content (Join-Path $Repo 'licenses\Traffic models.txt') -Encoding utf8))
Assert-That ($ModelCredits.Count -ge 17) "the model register gives its credits ($($ModelCredits.Count))"
foreach ($Credit in $ModelCredits) { Assert-That ($Credit -match 'CC BY 4\.0, https://') "a licence and a page: $Credit" }
$Cars = (Get-Content (Join-Path $Repo 'Content\Vehicles\CarPresentation.json') -Raw -Encoding utf8 | ConvertFrom-Json).cars
foreach ($Car in $Cars.PSObject.Properties) {
    if ($Car.Value.credit -notmatch '"([^"]+)"') { continue }
    $Title = $Matches[1]
    Assert-That (@($ModelCredits | Where-Object { $_.Contains("`"$Title`"") }).Count -gt 0) "the credit of $($Car.Name) is in licenses\Traffic models.txt"
}

# The race robot's judge (race-robot.ps1 -Log): good races pass, each known fault fails with its reason.
$RobotLog = Join-Path ([IO.Path]::GetTempPath()) "osds-race-robot-$PID.log"
function Invoke-RobotJudge([string[]]$Lines) {
    $Lines | Set-Content -Encoding utf8 $RobotLog
    $script:RobotSaid = (& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'race-robot.ps1') -Races 2 -Log $RobotLog) -join "`n"
    return $LASTEXITCODE
}
$RobotRace = 'LogOsdsRaceRobot: Display: RACEROBOT race {0} of 2: end=flag minutes=9.61 green=8.70 cars=12 finishers=12 stuck=0 off=1 laps=32 p95ms=28.1'
$One = $RobotRace -f 1
$Two = $RobotRace -f 2
try {
    Assert-That ((Invoke-RobotJudge @($One, $Two)) -eq 0 -and $RobotSaid -match '2 of 2 passed') 'race robot: two good races pass'
    foreach ($Fault in @(@('end=flag', 'end=timeout', 'timeout'), @('minutes=9.61', 'minutes=8.50', '8.50 min'), @('minutes=9.61', 'minutes=12.40', '12.40 min'),
            @('finishers=12', 'finishers=11', '11 of 12 cars finished'), @('stuck=0', 'stuck=1', '1 stuck car'), @('p95ms=28.1', 'p95ms=35.0', '35.0 ms'))) {
        $Code = Invoke-RobotJudge @($One, $Two.Replace($Fault[0], $Fault[1]))
        Assert-That ($Code -eq 1 -and $RobotSaid -match ('ERROR race 2: .*' + [regex]::Escape($Fault[2]))) "race robot: $($Fault[1]) fails"
    }
    Assert-That ((Invoke-RobotJudge @($One, 'RACEROBOT done: 1 of 2 races, the next race did not start: no track')) -eq 1 -and $RobotSaid -match 'ERROR 1 of 2 races ran.*did not start') 'race robot: a missing race fails with the reason'
    Assert-That ((Invoke-RobotJudge @('nothing')) -eq 2) 'race robot: a log with no race is no result'
}
finally { Remove-Item $RobotLog -Force -ErrorAction SilentlyContinue }

if ($Failed -gt 0) { Write-Host "$Failed helper test(s) failed."; exit 1 }
Write-Host 'Script helper tests passed.'
exit 0
