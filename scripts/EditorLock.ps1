<#
.SYNOPSIS
  One GPU Unreal Editor at a time on this PC, across every checkout and worktree,
  and a few headless test editors beside it.

.DESCRIPTION
  Dot-source this file, then wrap an editor run in Enter-EditorLock / Exit-EditorLock.
  The lock is a named Windows mutex, so Windows frees it when the process that holds
  it ends, even after a crash or a kill. Two editors at once fight over the GPU and
  over the MCP port (8000), so play tests, -game runs, captures and MCP sessions take it.
  Headless -nullrhi test runs (scripts\check.ps1) take a slot instead
  (Enter-HeadlessSlot / Exit-HeadlessSlot): they start without the MCP plugins, so they
  can run next to the GPU editor and next to each other.
#>

$script:EditorLockName = 'Global\OSDSEditor'
$script:EditorLock = $null
# Every script that starts a game for a picture or driving test also takes the GPU test lock
# (-GpuTest), before the editor lock: one GPU test at a time across all lanes, and the tests
# queue in the order they asked.
$script:GpuTestLockName = 'Global\OsdsGpuTest'
$script:GpuTestLock = $null

<#
  The arguments that keep a test game off the desktop: -RenderOffScreen (no window, no swap chain,
  no focus taken, Slate and the renderer still draw; the game's own 60 fps cap still paces it).
  -ShowWindow in the calling script gives the window back.
#>
function Get-TestWindowArgs([bool]$ShowWindow) {
    # A visible run: -FULLSCREEN is a borderless window at the screen's size in Unreal 5 (r.FullScreenMode 1,
    # windowed fullscreen, the default; -OsdsBorderless also sets it in builds that have it),
    # so a focus change cannot minimise it or change the display mode.
    if ($ShowWindow) { return @('-FULLSCREEN', '-OsdsBorderless') }
    return @('-RenderOffScreen')
}

# The holder notes (gpu-test-lock.txt, build-lock.txt) only tell the people waiting who has a lock.
# Other sessions read and write them at the same moment, so a note must never end a run: writes retry
# a few times and then only warn; reads share the file and give '' when they cannot read it.
function Write-LockNote([string]$Path, [string]$Text) {
    for ($I = 0; $I -lt 5; $I++) {
        try {
            New-Item -ItemType Directory -Force (Split-Path $Path) -ErrorAction Stop | Out-Null
            Set-Content -Encoding utf8 -Path $Path -Value $Text -ErrorAction Stop
            return
        }
        catch { Start-Sleep -Milliseconds 100 }
    }
    Write-Host "Could not write the lock note $Path (another process has it open); carrying on without it."
}

function Read-LockNote([string]$Path) {
    for ($I = 0; $I -lt 3; $I++) {
        try {
            if (-not $Path -or -not (Test-Path $Path)) { return '' }
            $F = [System.IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite, Delete')
            try { return (New-Object System.IO.StreamReader($F)).ReadToEnd().Trim() } finally { $F.Dispose() }
        }
        catch { Start-Sleep -Milliseconds 50 }
    }
    return ''
}

# The one wait loop for a named lock (the GPU test lock and the build lock use it): try once at
# once, and if it is held say so right away, naming the holder, then keep trying every
# -PollSeconds until -TimeoutMinutes. A holder that ended without releasing (abandoned) hands it over.
function Wait-LockWithHolder {
    param(
        [Parameter(Mandatory)][System.Threading.Mutex]$Mutex, [string]$Label, [string]$Why = '',
        [string]$HolderFile, [double]$TimeoutMinutes = 60, [double]$PollSeconds = 30
    )
    $Start = Get-Date
    $PollSpan = [TimeSpan]::FromSeconds($PollSeconds)
    $Wait = [TimeSpan]::Zero
    while ($true) {
        $Taken = $false
        try { $Taken = $Mutex.WaitOne($Wait) }
        catch [System.Threading.AbandonedMutexException] { $Taken = $true }
        if ($Taken) { return $true }
        $Wait = $PollSpan
        $Waited = [int]((Get-Date) - $Start).TotalMinutes
        $Who = 'unknown'
        $T = Read-LockNote $HolderFile; if ($T) { $Who = $T }
        Write-Host "Waiting for $Label held by $Who ($Why): $Waited min so far"
        if (((Get-Date) - $Start).TotalMinutes -ge $TimeoutMinutes) { return $false }
    }
}

function Wait-ZenSettled {
    # Unreal's Zen storage server (the derived data cache) stays up while an editor uses it and shuts down
    # a little after the last one exits. An editor that starts while it is shutting down can hang for minutes
    # in "ZenServer AutoLaunch" (2026-12-05: the Ocean Drive view check stalled 476 s right after the test
    # editor ended). With no editor running, wait for a closing Zen to finish before the next start.
    param([int]$TimeoutSeconds = 90)
    $Start = Get-Date
    while (@(Get-Process -Name 'zenserver' -ErrorAction SilentlyContinue).Count -gt 0 -and
           @(Get-Process -Name 'UnrealEditor*' -ErrorAction SilentlyContinue).Count -eq 0) {
        if (((Get-Date) - $Start).TotalSeconds -ge $TimeoutSeconds) {
            Write-Host "Zen still up $TimeoutSeconds s after the last editor ended (left as it is)."
            return
        }
        Start-Sleep -Milliseconds 500
    }
    $Waited = [int]((Get-Date) - $Start).TotalSeconds
    if ($Waited -gt 0) { Write-Host "Waited $Waited s for the last editor's Zen server to close." }
}

# Is this the command line of a game run from the editor program that draws on the GPU?
function Test-GameCommandLine([string]$CommandLine) {
    return ($CommandLine -match '(?i)(^|\s)"?-game"?(\s|$)') -and ($CommandLine -notmatch '(?i)(^|\s)"?-nullrhi"?(\s|$)')
}

function Get-RunningTestGames {
    # -ErrorAction Stop: a failed query must not look like "no game runs".
    @(Get-CimInstance Win32_Process -Filter "Name LIKE 'UnrealEditor%'" -ErrorAction Stop | Where-Object { Test-GameCommandLine $_.CommandLine })
}

# Windows frees the lock when the script that holds it is killed, but the game that script started can live
# on (2026-12-20: a speed run and a race shared the GPU for two minutes, and both measured nonsense). So the
# new holder also waits for any game still running. It never ends one: it may be somebody's.
function Wait-NoTestGame {
    param([double]$TimeoutMinutes = 60, [double]$PollSeconds = 5, [scriptblock]$Find = { Get-RunningTestGames })
    $Start = Get-Date
    $Said = $false
    while ($true) {
        try { $Games = @(& $Find) }
        catch { Write-Host "Could not list the running games ($($_.Exception.Message)); carrying on."; return $true }
        if ($Games.Count -eq 0) { return $true }
        if (-not $Said) { Write-Host "A game outlived its script (pid $(($Games | ForEach-Object { $_.ProcessId }) -join ', ')); waiting for it to end."; $Said = $true }
        if (((Get-Date) - $Start).TotalMinutes -ge $TimeoutMinutes) { return $false }
        Start-Sleep -Seconds $PollSeconds
    }
}

<#
  The map cache of a test run. All checkouts share one cache folder, and an unattended run keeps it to 2 GB
  (helper\cache-eviction.mjs), so runs threw out what the next one had to download again. A test run gets up to
  20 GB, but never so much that the disk goes under 15 GB free: what the cache holds now counts as room it has.
  Players are not touched: the game sets its own number from the settings (OsdsSavedPlaces).
#>
function Get-TestMapCacheGB {
    param([double]$FreeGB, [double]$HeldGB, [double]$KeepFreeGB = 15, [double]$MostGB = 20)
    # Whole GB, rounded down; 1 is the least the helper takes.
    return [int][math]::Max(1, [math]::Floor([math]::Min($MostGB, $HeldGB + $FreeGB - $KeepFreeGB)))
}

# Set by Enter-EditorLock and Enter-HeadlessSlot, taken back by their Exit. A number the caller set stays.
$script:MapCacheSetHere = $false
function Set-TestMapCache {
    param([string]$Folder = $(if ($env:OSDS_MAP_CACHE) { $env:OSDS_MAP_CACHE } else { Join-Path $env:LOCALAPPDATA 'OSDS\map-cache' }))
    if ($env:OSDS_MAP_CACHE_GB) { return }
    try {
        $Free = (New-Object System.IO.DriveInfo ([System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($Folder)))).AvailableFreeSpace
        $Held = 0L
        if (Test-Path -LiteralPath $Folder) { foreach ($F in (New-Object System.IO.DirectoryInfo $Folder).EnumerateFiles()) { try { $Held += $F.Length } catch { } } }
        $env:OSDS_MAP_CACHE_GB = [string](Get-TestMapCacheGB -FreeGB ($Free / 1GB) -HeldGB ($Held / 1GB))
        $script:MapCacheSetHere = $true
        Write-Host ("Map cache for this test run: up to {0} GB (holds {1:N1} GB, disk has {2:N0} GB free)." -f $env:OSDS_MAP_CACHE_GB, ($Held / 1GB), ($Free / 1GB))
    }
    catch { Write-Host "Could not size the map cache for this test run (it keeps its 2 GB): $($_.Exception.Message)" }
}
function Clear-TestMapCache {
    if ($script:MapCacheSetHere) { Remove-Item Env:OSDS_MAP_CACHE_GB -ErrorAction SilentlyContinue; $script:MapCacheSetHere = $false }
}

function Enter-EditorLock {
    param([int]$TimeoutMinutes = 60, [string]$Why = 'editor run', [switch]$GpuTest)
    if ($GpuTest) {
        $script:GpuTestLock = New-Object System.Threading.Mutex($false, $script:GpuTestLockName)
        # Who holds the lock, for the people waiting (the mutex itself does not say).
        $Holder = Join-Path $env:LOCALAPPDATA 'OSDS\gpu-test-lock.txt'
        $Start = Get-Date
        if (-not (Wait-LockWithHolder -Mutex $script:GpuTestLock -Label 'the GPU test lock' -Why $Why -HolderFile $Holder -TimeoutMinutes $TimeoutMinutes)) {
            Write-Host "Another GPU test held the lock for $TimeoutMinutes min. Gave up."
            $script:GpuTestLock.Dispose(); $script:GpuTestLock = $null
            return $false
        }
        Write-LockNote $Holder "$Why, since $((Get-Date).ToString('HH:mm:ss')), pid $PID"
        Write-Host "GPU test lock taken after $([int]((Get-Date) - $Start).TotalSeconds) s."
    }
    $script:EditorLock = New-Object System.Threading.Mutex($false, $script:EditorLockName)
    Write-Host "Waiting for the editor lock ($Why)..."
    try {
        if (-not $script:EditorLock.WaitOne([TimeSpan]::FromMinutes($TimeoutMinutes))) {
            Write-Host "Another OSDS editor run held the lock for $TimeoutMinutes min. Gave up."
            Exit-EditorLock
            return $false
        }
    }
    catch [System.Threading.AbandonedMutexException] {
        # The last holder ended without releasing it; the lock is now ours.
    }
    Write-Host 'Editor lock taken.'
    if ($GpuTest -and -not (Wait-NoTestGame -TimeoutMinutes $TimeoutMinutes)) {
        Write-Host "Another game ran on for $TimeoutMinutes min. Gave up."
        Exit-EditorLock
        return $false
    }
    Wait-ZenSettled
    Set-TestMapCache
    return $true
}

function Exit-EditorLock {
    Clear-TestMapCache
    if ($script:EditorLock) {
        try { $script:EditorLock.ReleaseMutex() } catch { }
        $script:EditorLock.Dispose()
        $script:EditorLock = $null
    }
    if ($script:GpuTestLock) {
        try { $script:GpuTestLock.ReleaseMutex() } catch { }
        $script:GpuTestLock.Dispose()
        $script:GpuTestLock = $null
        # Free: the holder file names nobody (load.csv logs the holder).
        $Holder = Join-Path $env:LOCALAPPDATA 'OSDS\gpu-test-lock.txt'
        Write-LockNote $Holder ''
    }
}

# Headless (-nullrhi) test runs use neither the GPU nor MCP port 8000, so they do not take
# the one-editor lock. They take one of a few slots instead, so several worktrees can test at
# once without running the PC out of memory. Each slot is its own named mutex
# (Global\OsdsHeadless0, 1, ...), not one semaphore: Windows frees a mutex when its
# holder dies, while a semaphore count taken by a killed script would stay taken.
$script:HeadlessSlot = $null
$script:HeadlessSlotMax = 3

function Get-HeadlessSlotCount {
    # How many headless test editors may run at once: -Slots, else $env:OSDS_TEST_SLOTS,
    # else what the free memory allows (keeping ReserveGB free; at least 2 with 20 GB free), from 1 to 3.
    # EditorPeakGB: a full -nullrhi test run peaked at 6.1 GB (working set, 2026-11-12).
    param([int]$Requested = 0, [double]$EditorPeakGB = 6.5, [double]$ReserveGB = 8)
    if ($Requested -le 0 -and $env:OSDS_TEST_SLOTS) { $Requested = [int]$env:OSDS_TEST_SLOTS }
    if ($Requested -gt 0) { return [int][math]::Min([math]::Max($Requested, 1), $script:HeadlessSlotMax) }
    try { $FreeGB = (Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory / 1MB } catch { return 1 }
    $N = [math]::Floor(($FreeGB - $ReserveGB) / $EditorPeakGB)
    # Two full test editors (about 6 GB each) fit side by side with 20 GB free.
    if ($FreeGB -ge 20) { $N = [math]::Max($N, 2) }
    return [int][math]::Min([math]::Max($N, 1), $script:HeadlessSlotMax)
}

function Enter-HeadlessSlot {
    param([int]$Slots = 1, [int]$TimeoutMinutes = 60, [string]$Why = 'headless test run')
    $Deadline = (Get-Date).AddMinutes($TimeoutMinutes)
    Write-Host "Waiting for a headless test slot (one of $Slots; $Why)..."
    while ($true) {
        for ($I = 0; $I -lt $Slots; $I++) {
            $M = New-Object System.Threading.Mutex($false, "Global\OsdsHeadless$I")
            $Taken = $false
            try { $Taken = $M.WaitOne(0) } catch [System.Threading.AbandonedMutexException] { $Taken = $true }
            if ($Taken) {
                $script:HeadlessSlot = $M
                Write-Host "Headless test slot $I taken."
                Wait-ZenSettled
                Set-TestMapCache
                return $true
            }
            $M.Dispose()
        }
        if ((Get-Date) -gt $Deadline) {
            Write-Host "All $Slots headless test slots stayed busy for $TimeoutMinutes min. Gave up."
            return $false
        }
        Start-Sleep -Seconds 2
    }
}

function Exit-HeadlessSlot {
    Clear-TestMapCache
    if ($script:HeadlessSlot) {
        try { $script:HeadlessSlot.ReleaseMutex() } catch { }
        $script:HeadlessSlot.Dispose()
        $script:HeadlessSlot = $null
    }
}

# One Unreal build at a time on this PC (issue #142). Unreal Build Tool has its own mutex, but
# a second Build.bat can still give up with "Build.bat is already running" (exit 4). The scripts
# that run Build.bat (check.ps1, realism.ps1, playtest.ps1) do it through Invoke-LockedBuild, which
# takes this lock first and queues behind the holder, with a line that names it.
# A named Windows mutex, so a crashed or killed holder frees it. The holder file is for the
# people waiting (the mutex itself does not say who has it).
$script:BuildLockName = 'Global\OsdsBuild'
$script:BuildLockHolderFile = Join-Path $env:LOCALAPPDATA 'OSDS\build-lock.txt'
$script:BuildLock = $null

function Get-BuildLockHolder([string]$HolderFile = $script:BuildLockHolderFile) {
    # The holder's pid and a note, or 'unknown'.
    $T = Read-LockNote $HolderFile
    if ($T) { return $T }
    return 'unknown'
}

function Enter-BuildLock {
    param(
        [double]$TimeoutMinutes = 60, [string]$Why = 'build', [double]$PollSeconds = 30,
        [string]$Name = $script:BuildLockName, [string]$HolderFile = $script:BuildLockHolderFile
    )
    $Mutex = New-Object System.Threading.Mutex($false, $Name)
    $Start = Get-Date
    if (-not (Wait-LockWithHolder -Mutex $Mutex -Label 'build lock' -Why $Why -HolderFile $HolderFile -TimeoutMinutes $TimeoutMinutes -PollSeconds $PollSeconds)) {
        Write-Host "Another build held the lock for $TimeoutMinutes min. Gave up."
        $Mutex.Dispose()
        return $false
    }
    $script:BuildLock = $Mutex
    Write-LockNote $HolderFile "pid $PID, $Why, since $((Get-Date).ToString('HH:mm:ss'))"
    Write-Host "Build lock taken after $([int]((Get-Date) - $Start).TotalSeconds) s."
    return $true
}

function Exit-BuildLock([string]$HolderFile = $script:BuildLockHolderFile) {
    if ($script:BuildLock) {
        Write-LockNote $HolderFile ''
        try { $script:BuildLock.ReleaseMutex() } catch { }
        $script:BuildLock.Dispose()
        $script:BuildLock = $null
    }
}

# Did Build.bat give up only because another build was running (exit 4 and its "already running"
# line)? Any other failure, a compile error included, is a real failure and is never retried.
function Test-BuildRefusedByOtherBuild([string[]]$Output, [int]$ExitCode) {
    if ($ExitCode -ne 4) { return $false }
    return [bool](@($Output) -match 'already running')
}

<#
  Tells Unreal Build Tool to stop at the first file that does not compile: without it one build went on for an
  hour after its first error (2026-12-22). The setting goes in Saved\UnrealBuildTool\BuildConfiguration.xml of
  this checkout, a file the tool reads for this project only (UnrealBuildTool XmlConfig.cs). The PC's own
  settings (AppData, Documents, ProgramData, the engine folder) are never opened. Other values in the file stay,
  a file that is not sound is left alone, and nothing is written when the value is right already. $env:OSDS_BUILD_STOP = '0' takes the value out, to see every error of a
  big join at once. The files that were already compiling when the first one failed may still finish.
#>
function Set-BuildStopsAtFirstError([string]$Root, [string]$Switch = $env:OSDS_BUILD_STOP) {
    $Ns = 'https://www.unrealengine.com/BuildConfiguration'
    $Stop = $Switch -ne '0'
    if (-not $Root -or -not (Get-ChildItem -LiteralPath $Root -Filter '*.uproject' -File -ErrorAction SilentlyContinue)) { return }
    $Saved = Join-Path $Root 'Saved'
    $Dir = Join-Path $Saved 'UnrealBuildTool'
    $File = Join-Path $Dir 'BuildConfiguration.xml'
    try {
        # Through a link the write could land outside this checkout.
        foreach ($Path in $Saved, $Dir, $File) {
            $Item = Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
            if ($Item -and ($Item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { Write-Host "$Path is a link: the build settings are left alone."; return }
        }
        $Text = if (Test-Path -LiteralPath $File) { [IO.File]::ReadAllText($File) } else { '' }
        if (-not $Text.Trim()) {
            if (-not $Stop) { return }
            $New = "<?xml version=`"1.0`" encoding=`"utf-8`" ?>`r`n<Configuration xmlns=`"$Ns`">`r`n  <ParallelExecutor>`r`n    <StopCompilationAfterNumErrors>1</StopCompilationAfterNumErrors>`r`n  </ParallelExecutor>`r`n</Configuration>`r`n"
        }
        else {
            $Xml = New-Object System.Xml.XmlDocument
            $Xml.PreserveWhitespace = $true
            $Xml.XmlResolver = $null
            try { $Xml.LoadXml($Text) } catch { Write-Host "$File is not sound XML: left alone, so a build does not stop at its first error."; return }
            $Top = $Xml.DocumentElement
            if ($Top.LocalName -ne 'Configuration' -or $Top.NamespaceURI -ne $Ns) { Write-Host "$File is not a build configuration: left alone."; return }
            $Names = New-Object System.Xml.XmlNamespaceManager $Xml.NameTable
            $Names.AddNamespace('b', $Ns)
            $Value = $Top.SelectSingleNode('b:ParallelExecutor/b:StopCompilationAfterNumErrors', $Names)
            if ($Stop) {
                if ($Value -and $Value.InnerText.Trim() -eq '1') { return }
                if (-not $Value) {
                    $Group = $Top.SelectSingleNode('b:ParallelExecutor', $Names)
                    if (-not $Group) { $Group = $Top.AppendChild($Xml.CreateElement('ParallelExecutor', $Ns)) }
                    $Value = $Group.AppendChild($Xml.CreateElement('StopCompilationAfterNumErrors', $Ns))
                }
                $Value.InnerText = '1'
            }
            else {
                if (-not $Value) { return }
                $Group = $Value.ParentNode
                [void]$Group.RemoveChild($Value)
                if (-not $Group.SelectSingleNode('*')) { [void]$Group.ParentNode.RemoveChild($Group) }
            }
            # It is written as UTF-8: a first line that names another encoding would make the file unreadable.
            if ($Xml.FirstChild -is [System.Xml.XmlDeclaration]) { $Xml.FirstChild.Encoding = 'utf-8' }
            $New = $Xml.OuterXml
        }
        New-Item -ItemType Directory -Force $Dir | Out-Null
        [IO.File]::WriteAllText($File, $New, (New-Object System.Text.UTF8Encoding $false))
        Write-Host $(if ($Stop) { "Builds of this checkout stop at the first broken file from now on (OSDS_BUILD_STOP=0 shows every error)." } else { 'Builds of this checkout go on after a broken file (OSDS_BUILD_STOP=0).' })
    }
    catch { Write-Host "Could not write ${File}: $($_.Exception.Message). The build runs with the settings it finds." }
}

<#
  Runs Build.bat under the build lock; returns its exit code (1 when the lock timed out).
  -AfterLock runs once the lock is ours (so a GPU-test throttle is read after the wait, not before)
  and returns extra Build.bat arguments. A build another tool started outside the scripts can still
  make Build.bat answer exit 4 "already running": that waits 30 s and tries again until the timeout.
  Any other failure is returned at once.
#>
function Invoke-LockedBuild {
    param(
        [Parameter(Mandatory)][string]$BuildBat, [string[]]$BuildArgs = @(), [string]$Why = 'build',
        [double]$TimeoutMinutes = 60, [scriptblock]$AfterLock, [double]$RetrySeconds = 30
    )
    if (-not (Enter-BuildLock -TimeoutMinutes $TimeoutMinutes -Why $Why)) { return 1 }
    try {
        # @() around the whole thing: a single returned string must stay a one-item array (splatting a string splats its characters).
        $Extra = @(if ($AfterLock) { & $AfterLock })
        # Under the lock, so no other build of the scripts reads a half-written file.
        foreach ($Arg in $BuildArgs) { if ($Arg -match '^"?-Project="?([^"]+)"?$') { Set-BuildStopsAtFirstError (Split-Path -Parent $Matches[1]) } }
        $Deadline = (Get-Date).AddMinutes($TimeoutMinutes)
        while ($true) {
            Write-Host 'Building OSDSEditor (Win64 Development)...'
            $Out = @()
            & $BuildBat @BuildArgs @Extra | ForEach-Object { Write-Host $_; $Out += [string]$_ }
            $Code = $LASTEXITCODE
            if ((Test-BuildRefusedByOtherBuild $Out $Code) -and (Get-Date) -lt $Deadline) {
                Write-Host "Waiting for build lock held by another Build.bat (exit $Code); trying again in $RetrySeconds s."
                Start-Sleep -Seconds $RetrySeconds
                continue
            }
            return $Code
        }
    }
    finally { Exit-BuildLock }
}

<#
  A run on a binary older than the code is a run on the wrong game (twice a refused build let a
  drive measure the old binary). Stale = a module's library is missing, or a file that gets compiled
  (*.cpp, *.h, *.inl, *.cs, which includes *.Build.cs) was written after it (2 s of slack
  for file-system time rounding). Notes, data and other files do not count: Unreal Build Tool would
  not relink for them. A source tree that cannot be read counts as stale (fail closed).
  Each folder Source\<Module> is compared with its own Binaries\Win64\UnrealEditor-<Module>.dll: a build
  writes only the libraries whose code changed, so one module's new file says nothing about another's.
  The build rules (*.Target.cs and each module's *.Build.cs) are compared with the newest library: Unreal Build Tool only
  plans again for them and links a library again when its own commands changed, so one library may rightly stay older.
  With -Binary (a packaged game, one file) all of Source is compared with that file.
#>
function Get-ModuleBinaries([string]$Root) {
    # Every module folder with code in it, its newest compiled file (without the *.Build.cs) and the library it becomes. Throws when Source cannot be read.
    foreach ($Dir in Get-ChildItem -LiteralPath (Join-Path $Root 'Source') -Directory -ErrorAction Stop) {
        $Files = @(Get-ChildItem -LiteralPath $Dir.FullName -Recurse -File -ErrorAction Stop)
        if (Get-NewestSource $Files) { [pscustomobject]@{ Module = $Dir.Name; Newest = (Get-NewestSource @($Files | Where-Object { $_.Name -notlike '*.Build.cs' })); Binary = (Join-Path $Root "Binaries\Win64\UnrealEditor-$($Dir.Name).dll") } }
    }
}

function Get-NewestSource($Files) {
    @($Files) | Where-Object { $_ -and $_.Extension -in '.cpp', '.h', '.inl', '.cs' } | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
}

function Get-StaleBinary {
    param([string]$Root, [string]$Binary = '')
    $Fmt = 'yyyy-MM-dd HH:mm:ss'
    $Source = Join-Path $Root 'Source'
    if ($Binary -and -not (Test-Path -LiteralPath $Binary)) { return [pscustomobject]@{ Stale = $true; Reason = "no binary at $Binary"; Newest = $null } }
    try {
        if ($Binary) { $Pairs = @([pscustomobject]@{ Newest = (Get-NewestSource (Get-ChildItem -LiteralPath $Source -Recurse -File -ErrorAction Stop)); Binary = $Binary }) }
        else {
            $Pairs = @(Get-ModuleBinaries $Root)
            if ($Pairs.Count -eq 0) { return [pscustomobject]@{ Stale = $true; Newest = $null; Reason = "no module with code under $Source" } }
            foreach ($P in $Pairs) { if (-not (Test-Path -LiteralPath $P.Binary)) { return [pscustomobject]@{ Stale = $true; Reason = "no binary at $($P.Binary)"; Newest = $null } } }
            $Loose = Get-NewestSource @(@(Get-ChildItem -LiteralPath $Source -File -ErrorAction Stop) + @(Get-ChildItem -LiteralPath $Source -Recurse -File -Filter '*.Build.cs' -ErrorAction Stop))
            if ($Loose) { $Pairs += [pscustomobject]@{ Newest = $Loose; Binary = ($Pairs | Sort-Object { (Get-Item -LiteralPath $_.Binary).LastWriteTimeUtc } -Descending | Select-Object -First 1).Binary } }
        }
    }
    catch {
        return [pscustomobject]@{ Stale = $true; Newest = $null; Reason = "cannot read $Source to compare it with the binary ($($_.Exception.Message))" }
    }
    foreach ($P in $Pairs) {
        if (-not $P.Newest) { continue }
        $BinTime = (Get-Item -LiteralPath $P.Binary).LastWriteTimeUtc
        if ($P.Newest.LastWriteTimeUtc -gt $BinTime.AddSeconds(2)) {
            return [pscustomobject]@{
                Stale = $true; Newest = $P.Newest.FullName
                Reason = "newest source $($P.Newest.FullName) was written $($P.Newest.LastWriteTimeUtc.ToLocalTime().ToString($Fmt)), the binary $($P.Binary) $($BinTime.ToLocalTime().ToString($Fmt))"
            }
        }
    }
    $Last = @($Pairs | Where-Object { $_.Newest } | ForEach-Object { $_.Newest } | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1)
    return [pscustomobject]@{ Stale = $false; Reason = ''; Newest = $(if ($Last.Count) { $Last[0].FullName } else { $null }) }
}

function Stop-ProcessTree {
    param([int]$ProcessId)
    & taskkill.exe /T /F /PID $ProcessId 2>&1 | Out-Null
}

<#
  C:\aiwork\GPU-BUSY: one line that tells the other lanes this lane uses the GPU, and until when
  (holder=lane-view, start=<UTC>, end_estimate=<UTC>, purpose=<text>). Set it before a GPU slot
  (a build or a game launch) and clear it in a finally block. scripts\gpu-wait.ps1 waits on it.
#>
$script:GpuBusyFile = 'C:\aiwork\GPU-BUSY'
function Set-GpuBusy([string]$Purpose, [double]$Minutes, [string]$Holder = 'lane-view') {
    try {
        New-Item -ItemType Directory -Force (Split-Path $script:GpuBusyFile) | Out-Null
        $Now = (Get-Date).ToUniversalTime()
        "holder=$Holder, start=$($Now.ToString('yyyy-MM-ddTHH:mm:ssZ')), end_estimate=$($Now.AddMinutes($Minutes).ToString('yyyy-MM-ddTHH:mm:ssZ')), purpose=$($Purpose -replace '[\r\n,]+', ' ')" |
            Set-Content -Encoding ascii $script:GpuBusyFile
    } catch { Write-Host "Could not write $($script:GpuBusyFile): $_" }
}
function Clear-GpuBusy([string]$Holder = 'lane-view') {
    # Only our own line: another lane may hold it now.
    if ((Test-Path $script:GpuBusyFile) -and (Get-Content $script:GpuBusyFile -Raw) -match "holder=$Holder,") { Remove-Item $script:GpuBusyFile -Force -ErrorAction SilentlyContinue }
}
function Read-GpuBusy {
    if (-not (Test-Path $script:GpuBusyFile)) { return $null }
    $T = Get-Content $script:GpuBusyFile -Raw
    $End = if ($T -match 'end_estimate=(\S+?),') { [datetime]::Parse($Matches[1], [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AdjustToUniversal) } else { $null }
    return [pscustomobject]@{ Text = $T.Trim(); End = $End; Stale = ($End -and (Get-Date).ToUniversalTime() -gt $End.AddMinutes(30)) }
}

<#
  Is a GPU test (a visible or off-screen game that took -GpuTest) running right now? True while
  the Global\OsdsGpuTest mutex is held by another process. Probes with a zero-wait grab and lets go
  at once; a mutex nobody ever created is not held.
#>
function Test-GpuTestLockHeld {
    $M = $null
    try { $Open = [System.Threading.Mutex]::TryOpenExisting($script:GpuTestLockName, [ref]$M) } catch { return $false }
    if (-not $Open) { return $false }
    try {
        $Got = $false
        try { $Got = $M.WaitOne(0) } catch [System.Threading.AbandonedMutexException] { $Got = $true }
        if ($Got) { try { $M.ReleaseMutex() } catch { }; return $false }
        return $true
    }
    finally { $M.Dispose() }
}

<#
  What a build or a headless test run does so a game someone is watching stays smooth (issue #69):
  with a GPU test running, start at BelowNormal priority and let Unreal Build Tool run half the
  cores' worth of compile actions (-MaxParallelActions; 4 of 8). With no GPU test: nothing changes
  (Normal priority, MaxParallelActions 0 = no argument, UBT picks its own number).
  $env:OSDS_THROTTLE_ACTIONS overrides the number of actions.
#>
# Why a headless test run's log cannot be trusted as a pass: the editor crashed, or tests it found never
# finished. A crash stops the queue, so counting the finished tests alone reads a crashed run as a pass
# (2026-12-06: "85 passed, CHECKS PASSED" for a run of 373 that asserted in its 86th test).
function Get-TestRunBrokenReasons([string[]]$Lines) {
    $Reasons = @()
    $Crash = @($Lines | Where-Object { $_ -match '=== Critical error: ===|appError called:|Assertion failed:|Unhandled Exception:|LowLevelFatalError' } | Select-Object -First 1)
    if ($Crash.Count -gt 0) { $Reasons += "the editor crashed: $($Crash[0].Trim())" }
    $Found = 0
    $Finished = 0
    $Open = @{}
    foreach ($Line in $Lines) {
        if ($Line -match 'Found (\d+) automation tests') { $Found = [int]$Matches[1] }
        elseif ($Line -match 'Test Started\. Name=\{[^}]*\} Path=\{([^}]*)\}') { $Open[$Matches[1]] = $true }
        elseif ($Line -match 'Test Completed\. Result=\{\w+\} Name=\{[^}]*\} Path=\{([^}]*)\}') { $Finished++; $Open.Remove($Matches[1]) }
        elseif ($Line -match 'Test Skipped\. Name=\{[^}]*\} Reason=\{.*\} Path=\{([^}]*)\}') { $Finished++; $Open.Remove($Matches[1]) }
    }
    foreach ($Path in $Open.Keys) { $Reasons += "$Path started and never finished" }
    if ($Found -gt $Finished) { $Reasons += "$Finished of $Found tests finished" }
    return ,$Reasons
}

# "a.b=0,c.d=1" as the console commands of -ExecCmds: "a.b 0, c.d 1".
function ConvertTo-ExecCmds([string]$CVars) {
    return @($CVars -split ',' | Where-Object { $_ } | ForEach-Object { $_ -replace '=', ' ' }) -join ', '
}

function Get-TestExecCmds([string]$Filter, [string]$Tier = 'full', [string]$CVars = '') {
    # What -ExecCmds runs in the test editor: the console variables ("a.b=0,c.d=1"), then the tests. The engine
    # splits its commands at commas, and the automation controller splits its own at semicolons.
    $Set = if ($CVars) { (ConvertTo-ExecCmds $CVars) + ', ' } else { '' }
    # The fast tier filters on the [Slow] tags in Config\Tests\Tags.ini (Unreal's own tag filter).
    $Run = if ($Tier -eq 'fast') { "Automation SetTagFilter NOT Slow;RunTests $Filter;Quit" } else { "Automation RunTests $Filter;Quit" }
    return $Set + $Run
}

function Read-TestResults([string[]]$Lines) {
    # The finished tests of an automation log, and each failed one with every error it reported.
    $Results = New-Object System.Collections.Generic.List[object]
    $Failures = New-Object System.Collections.Generic.List[object]
    $Current = $null
    foreach ($Line in $Lines) {
        if ($Line -match 'Test Completed\. Result=\{(\w+)\} Name=\{([^}]*)\} Path=\{([^}]*)\}') {
            $Results.Add([pscustomobject]@{ Result = $Matches[1]; Path = $Matches[3] })
            $Current = $null
            # A skipped test (CanRunInEnvironment) is neither passed nor failed; check.ps1 prints its reason.
            if ($Matches[1] -notin 'Success', 'Skipped') {
                $Current = [pscustomobject]@{ Path = $Matches[3]; Errors = (New-Object System.Collections.Generic.List[string]) }
                $Failures.Add($Current)
            }
        }
        elseif ($Current -and $Line -match 'LogAutomationController: Error: (.*)') { $Current.Errors.Add($Matches[1]) }
    }
    return [pscustomobject]@{ Results = $Results.ToArray(); Failures = $Failures.ToArray() }
}

function Get-PhysicalCores {
    # 8 on the project PC; Environment.ProcessorCount counts hyper-threads too.
    $Cores = 0
    try { $Cores = [int]((Get-CimInstance Win32_Processor | Measure-Object NumberOfCores -Sum).Sum) } catch { $Cores = 0 }
    if ($Cores -le 0) { $Cores = [int][math]::Max(2, [Environment]::ProcessorCount / 2) }
    return $Cores
}

function Get-LowImpactSettings {
    param([bool]$GpuTestRunning, [int]$Cores = 0)
    if ($Cores -le 0) { $Cores = Get-PhysicalCores }
    if (-not $GpuTestRunning) { return [pscustomobject]@{ Throttle = $false; Priority = 'Normal'; MaxParallelActions = 0 } }
    $Actions = [int][math]::Max(2, [math]::Floor($Cores / 2))
    if ($env:OSDS_THROTTLE_ACTIONS -and [int]$env:OSDS_THROTTLE_ACTIONS -gt 0) { $Actions = [int]$env:OSDS_THROTTLE_ACTIONS }
    return [pscustomobject]@{ Throttle = $true; Priority = 'BelowNormal'; MaxParallelActions = $Actions }
}

<#
  How many files a build may compile at once. Unreal Build Tool starts one a core and looks only at the free
  RAM; Windows also has a limit on memory that is promised (committed), and a compile over it is killed
  (2026-12-22: at 46.5 of 48 GB). So: (free to commit - 6 GB) / 2.2 GB a compile, at least 2.
  2.2 GB and 6 GB are guesses until a build is measured.
  Limit is the number for -MaxParallelActions, 0 = pass nothing. The tool drops its own RAM rule
  (free RAM / 1.5 GB) once a number is given, so a number is given only when it is lower than the tool's own.
  $env:OSDS_MAX_JOBS: a number is used as it is, 0 = no memory rule. The limit beside a watched game
  (-GpuTestLimit) still holds: the lower one counts.
  It looks once, at the start: a game or a render started later can still fill the memory.
#>
function Get-CompileCount {
    param([double]$FreeCommitGB = -1, [double]$FreeRamGB = -1, [int]$Cores = 0, [string]$Asked = $env:OSDS_MAX_JOBS, [int]$GpuTestLimit = 0,
        [double]$GBPerCompile = 2.2, [double]$ReserveGB = 6)
    $Lower = { param([int]$N) if ($GpuTestLimit -gt 0 -and ($N -le 0 -or $GpuTestLimit -lt $N)) { $GpuTestLimit } else { $N } }
    $Number = 0
    if ($Asked -and [int]::TryParse($Asked, [ref]$Number) -and $Number -ge 0) {
        $Limit = & $Lower $Number
        return [pscustomobject]@{ Limit = $Limit; Text = "Compiles: $(if ($Limit) { $Limit } else { 'as the build tool picks' }) (OSDS_MAX_JOBS=$Number)" }
    }
    if ($FreeCommitGB -lt 0 -or $FreeRamGB -lt 0) {
        try {
            $Os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
            if ($FreeCommitGB -lt 0) { $FreeCommitGB = $Os.FreeVirtualMemory / 1MB }
            if ($FreeRamGB -lt 0) { $FreeRamGB = $Os.FreePhysicalMemory / 1MB }
        }
        catch {
            $Limit = & $Lower 0
            return [pscustomobject]@{ Limit = $Limit; Text = "Compiles: $(if ($Limit) { $Limit } else { 'as the build tool picks' }) (free memory not known)" }
        }
    }
    if ($Cores -le 0) { $Cores = Get-PhysicalCores }
    $Tool = [int][math]::Max(1, [math]::Min($Cores, [math]::Floor($FreeRamGB / 1.5)))
    $Mine = [int][math]::Max(2, [math]::Floor(($FreeCommitGB - $ReserveGB) / $GBPerCompile))
    $Limit = if ($Mine -lt $Tool) { $Mine } else { 0 }
    if ($GpuTestLimit -gt 0) { $Limit = [int][math]::Min($GpuTestLimit, [math]::Min($Mine, $Tool)) }
    $Shown = if ($Limit) { "$Limit" } else { "$Tool, the build tool's own number" }
    return [pscustomobject]@{ Limit = $Limit; Text = [string]::Format([Globalization.CultureInfo]::InvariantCulture, 'Compiles: {0} ({1:N1} GB free to commit)', $Shown, $FreeCommitGB) }
}
