<#
.SYNOPSIS
  Self-tests of the build, log and proof helpers that need no Unreal (scripts\check.ps1 runs them after Test-Helpers.ps1).

.DESCRIPTION
  Covers: a build stops at its first broken file (and only this checkout's settings are written), the number of
  compiles from free memory, an old library named per module, earlier logs kept, slow tests named, the proof of a
  full test run for release.ps1, the video memory line, and the race robot's -CVars and -GameExe. Works in a new
  folder under the temp folder and starts no game. Exit 0 when all pass.
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'CheckLib.ps1')
. (Join-Path $PSScriptRoot 'GpuPower.ps1')
$Failed = 0
function Assert-That([bool]$Condition, [string]$What) {
    if ($Condition) { Write-Host "  ok   $What" } else { Write-Host "  FAIL $What"; $script:Failed++ }
}
function Set-Written([string]$Path, [double]$MinutesAgo) { (Get-Item -LiteralPath $Path).LastWriteTimeUtc = [datetime]::UtcNow.AddMinutes(-$MinutesAgo) }

Write-Host 'Build helper tests'
$Tmp = Join-Path ([IO.Path]::GetTempPath()) "osds-build-helpers-$PID"
New-Item -ItemType Directory -Force $Tmp | Out-Null
$EnvWas = @{ OSDS_BUILD_STOP = $env:OSDS_BUILD_STOP; OSDS_MAX_JOBS = $env:OSDS_MAX_JOBS }
$env:OSDS_BUILD_STOP = $null; $env:OSDS_MAX_JOBS = $null
try {
    # A build stops at the first broken file.
    $Shop = Join-Path $Tmp 'game one'
    New-Item -ItemType Directory -Force $Shop | Out-Null
    $Xml = Join-Path $Shop 'Saved\UnrealBuildTool\BuildConfiguration.xml'
    function Get-StopValue { $D = New-Object System.Xml.XmlDocument; $D.Load($Xml); return "$($D.Configuration.ParallelExecutor.StopCompilationAfterNumErrors)" }
    Set-BuildStopsAtFirstError $Shop 6>$null
    Assert-That (-not (Test-Path $Xml)) 'a folder that is no Unreal project gets no build settings'
    Set-Content (Join-Path $Shop 'X.uproject') '{}'
    $Said = @(Set-BuildStopsAtFirstError $Shop 6>&1) -join ' '
    Assert-That ((Get-StopValue) -eq '1' -and $Said -match 'stop at the first broken file') 'no file yet: it is made, with the value 1, and says so'
    Set-Written $Xml 60; $Was = (Get-Item $Xml).LastWriteTimeUtc
    $Said = @(Set-BuildStopsAtFirstError $Shop 6>&1) -join ' '
    Assert-That ((Get-Item $Xml).LastWriteTimeUtc -eq $Was -and -not $Said) 'a second call writes nothing and leaves the date alone'
    Set-Content $Xml ''
    Set-BuildStopsAtFirstError $Shop 6>$null
    Assert-That ((Get-StopValue) -eq '1') 'an empty file is filled'
    # What the build tool itself writes when there is no file.
    Set-Content $Xml "<?xml version=`"1.0`" encoding=`"utf-8`" ?>`r`n<Configuration xmlns=`"https://www.unrealengine.com/BuildConfiguration`">`r`n</Configuration>"
    Set-BuildStopsAtFirstError $Shop 6>$null
    Assert-That ((Get-StopValue) -eq '1') "the build tool's own empty settings get the value"
    $Other = '<?xml version="1.0" encoding="utf-8" ?><Configuration xmlns="https://www.unrealengine.com/BuildConfiguration"><!-- mine --><BuildConfiguration><MaxParallelActions>3</MaxParallelActions></BuildConfiguration><ParallelExecutor><ProcessPriority>Idle</ProcessPriority><StopCompilationAfterNumErrors>9</StopCompilationAfterNumErrors></ParallelExecutor></Configuration>'
    Set-Content $Xml $Other
    Set-BuildStopsAtFirstError $Shop 6>$null
    $Text = Get-Content $Xml -Raw
    Assert-That ((Get-StopValue) -eq '1' -and $Text -match '<!-- mine -->' -and $Text -match '<MaxParallelActions>3<' -and $Text -match '<ProcessPriority>Idle<') 'other settings and comments stay, one value changes'
    Set-BuildStopsAtFirstError $Shop -Switch '0' 6>$null
    $Text = Get-Content $Xml -Raw
    Assert-That ($Text -notmatch 'StopCompilation' -and $Text -match '<ProcessPriority>Idle<') 'OSDS_BUILD_STOP=0 takes only this value out'
    [IO.File]::WriteAllText($Xml, ($Other -replace 'utf-8', 'utf-16'), [Text.Encoding]::Unicode)
    Set-BuildStopsAtFirstError $Shop 6>$null
    Assert-That ((Get-StopValue) -eq '1' -and (Get-Content $Xml -Raw) -notmatch 'utf-16') 'a file in another encoding can still be read after the change'
    Set-Content $Xml '<Configuration><broken'
    $Said = @(Set-BuildStopsAtFirstError $Shop 6>&1) -join ' '
    Assert-That ((Get-Content $Xml -Raw).Trim() -eq '<Configuration><broken' -and $Said -match 'not sound XML') 'a broken file is left alone, with a line'
    Set-Content $Xml '<Other/>'
    Set-BuildStopsAtFirstError $Shop 6>$null
    Assert-That ((Get-Content $Xml -Raw).Trim() -eq '<Other/>') 'a file of another kind is left alone'
    $Linked = Join-Path $Tmp 'linked'; $Away = Join-Path $Tmp 'away'
    New-Item -ItemType Directory -Force $Linked, $Away | Out-Null
    Set-Content (Join-Path $Linked 'X.uproject') '{}'
    New-Item -ItemType Junction -Path (Join-Path $Linked 'Saved') -Target $Away | Out-Null
    $Said = @(Set-BuildStopsAtFirstError $Linked 6>&1) -join ' '
    Assert-That (@(Get-ChildItem $Away -Recurse).Count -eq 0 -and $Said -match 'is a link') 'nothing is written through a link out of the checkout'
    [IO.Directory]::Delete((Join-Path $Linked 'Saved'))
    $Code = (Get-Command Set-BuildStopsAtFirstError).Definition
    Assert-That ($Code -notmatch 'APPDATA|SpecialFolder|USERPROFILE|ProgramData|Epic Games') "no path to the PC's own Unreal settings in the function"

    # The build function sets it for the project it builds.
    Remove-Item $Xml
    $Fake = Join-Path $Tmp 'fake-build.cmd'
    Set-Content -Encoding ascii $Fake "@exit /b 0"
    $script:BuildLockName = "Global\OsdsBuildSelfTestD$PID"; $script:BuildLockHolderFile = Join-Path $Tmp 'holder.txt'
    $Code = Invoke-LockedBuild -BuildBat $Fake -BuildArgs @('OSDSEditor', "-Project=$(Join-Path $Shop 'X.uproject')") -Why 'self-test' -TimeoutMinutes 1 6>&1 | Where-Object { $_ -is [int] }
    Assert-That ($Code -eq 0 -and (Get-StopValue) -eq '1') 'a build of the scripts sets it for its own project first (a path with a space)'
    Assert-That ((Get-Content (Join-Path $PSScriptRoot 'package.ps1') -Raw) -match 'Set-BuildStopsAtFirstError \$Root[\s\S]+RunUAT\.bat') 'package.ps1 sets it before RunUAT'

    # How many files compile at once.
    $C = Get-CompileCount -FreeCommitGB 22.8 -FreeRamGB 20 -Cores 8
    Assert-That ($C.Limit -eq 7 -and $C.Text -eq 'Compiles: 7 (22.8 GB free to commit)') '22.8 GB free to commit: 7 compiles, not 8'
    Assert-That ((Get-CompileCount -FreeCommitGB 40 -FreeRamGB 30 -Cores 8).Limit -eq 0) 'enough memory: the build tool picks, no argument'
    Assert-That ((Get-CompileCount -FreeCommitGB 7 -FreeRamGB 20 -Cores 8).Limit -eq 2) 'never fewer than 2 by this rule'
    Assert-That ((Get-CompileCount -FreeCommitGB 22.8 -FreeRamGB 6 -Cores 8).Limit -eq 0) "short of RAM: the tool's own lower number is not raised"
    Assert-That ((Get-CompileCount -FreeCommitGB 40 -FreeRamGB 30 -Cores 8 -GpuTestLimit 4).Limit -eq 4) 'beside a watched game: its limit'
    Assert-That ((Get-CompileCount -FreeCommitGB 11 -FreeRamGB 30 -Cores 8 -GpuTestLimit 4).Limit -eq 2) 'beside a watched game with little memory: the lower one'
    Assert-That ((Get-CompileCount -FreeCommitGB 11 -FreeRamGB 30 -Cores 8 -Asked '5').Limit -eq 5) 'OSDS_MAX_JOBS=5 wins over the memory rule'
    Assert-That ((Get-CompileCount -FreeCommitGB 11 -FreeRamGB 30 -Cores 8 -Asked '0').Limit -eq 0) 'OSDS_MAX_JOBS=0 is as before'
    Assert-That ((Get-CompileCount -FreeCommitGB 11 -FreeRamGB 30 -Cores 8 -Asked '0' -GpuTestLimit 4).Limit -eq 4) 'and a watched game keeps its limit'
    Assert-That ((Get-CompileCount -FreeCommitGB 22.8 -FreeRamGB 20 -Cores 8 -Asked 'many').Limit -eq 7) 'a word in OSDS_MAX_JOBS is not a number: the memory rule'
    Assert-That ((Get-CompileCount).Text -match '^Compiles: \d+.* GB free to commit\)$') 'it reads the memory of this PC'
    foreach ($Name in 'check', 'package') { Assert-That ((Get-Content (Join-Path $PSScriptRoot "$Name.ps1") -Raw) -match 'Get-CompileCount -GpuTestLimit') "$Name.ps1 uses it" }

    # Each module has its own library.
    $Mods = Join-Path $Tmp 'mods'
    New-Item -ItemType Directory -Force "$Mods\Source\OSDS\Private", "$Mods\Source\OsdsUpscaler", "$Mods\Source\Empty", "$Mods\Binaries\Win64" | Out-Null
    $Big = "$Mods\Source\OSDS\Private\A.cpp"; $Small = "$Mods\Source\OsdsUpscaler\B.cpp"; $Target = "$Mods\Source\OSDSEditor.Target.cs"
    $BigDll = "$Mods\Binaries\Win64\UnrealEditor-OSDS.dll"; $SmallDll = "$Mods\Binaries\Win64\UnrealEditor-OsdsUpscaler.dll"
    $Rules = "$Mods\Source\OsdsUpscaler\OsdsUpscaler.Build.cs"
    foreach ($F in $Big, $Small, $Target, $Rules, $BigDll, $SmallDll) { Set-Content $F 'x' }
    Set-Written $Rules 70
    Set-Written $Big 60; Set-Written $BigDll 50; Set-Written $Small 10; Set-Written $SmallDll 5; Set-Written $Target 70
    Assert-That (-not (Get-StaleBinary -Root $Mods).Stale) 'a new file and library of one module does not make the other old'
    Set-Written $Small 1
    $St = Get-StaleBinary -Root $Mods
    Assert-That ($St.Stale -and $St.Reason -match 'B\.cpp' -and $St.Reason -match 'UnrealEditor-OsdsUpscaler\.dll') 'a newer file is old against its own library, and both are named'
    Set-Written $Small 10; Set-Written $Big 1
    Assert-That ((Get-StaleBinary -Root $Mods).Reason -match 'A\.cpp.*UnrealEditor-OSDS\.dll') 'the game module too, although the other library is newer'
    Set-Written $Big 60; Set-Written $Target 30
    Assert-That (-not (Get-StaleBinary -Root $Mods).Stale) 'a target file older than the newest library is built'
    Set-Written $Target 1
    Assert-That ((Get-StaleBinary -Root $Mods).Stale) 'a target file newer than every library is not'
    Set-Written $Target 70; Set-Written $Small 60; Set-Written $SmallDll 55; Set-Written $Rules 52
    Assert-That (-not (Get-StaleBinary -Root $Mods).Stale) 'a newer Build.cs with a build after it does not make a library old that had no reason to be linked again'
    Set-Written $Rules 1
    Assert-That ((Get-StaleBinary -Root $Mods).Reason -match 'OsdsUpscaler\.Build\.cs') 'a Build.cs newer than every library does'
    Set-Written $Rules 70; Set-Written $Small 10; Remove-Item $SmallDll
    Assert-That ((Get-StaleBinary -Root $Mods).Reason -match 'no binary at .*OsdsUpscaler') 'a module without its library is named'
    $Packed = "$Mods\OSDS.exe"; Set-Content $Packed 'x'; Set-Written $Packed 30
    Assert-That ((Get-StaleBinary -Root $Mods -Binary $Packed).Stale) 'a packaged game is compared with all the code'
    Set-Written $Packed 2
    Assert-That (-not (Get-StaleBinary -Root $Mods -Binary $Packed).Stale) 'and is current when it is newer than all of it'
    Assert-That ((Get-Content (Join-Path $PSScriptRoot 'preflight.ps1') -Raw) -notmatch 'UnrealEditor-OSDS\.dll') 'preflight.ps1 looks at every module'

    # The log of the run before is kept.
    $Logs = Join-Path $Tmp 'Logs'; New-Item -ItemType Directory -Force $Logs | Out-Null
    $Log = Join-Path $Logs 'OsdsChecks.log'
    Assert-That ((Save-EarlierLog $Log) -eq '') 'no earlier log: nothing to keep'
    Set-Content $Log 'first'; (Get-Item $Log).LastWriteTime = [datetime]'2026-12-22T21:56:01'
    $Kept = Save-EarlierLog $Log
    Assert-That ($Kept -eq (Join-Path $Logs 'Earlier\OsdsChecks-20261222-215601.log') -and (Get-Content $Kept) -eq 'first' -and -not (Test-Path $Log)) 'an earlier log moves to Earlier under its time'
    Set-Content $Log 'second'; (Get-Item $Log).LastWriteTime = [datetime]'2026-12-22T21:56:01'
    Assert-That ((Get-Content (Save-EarlierLog $Log)) -eq 'second' -and (Get-Content $Kept) -eq 'first') 'two logs of one second are both kept'
    Set-Content (Join-Path $Logs 'Earlier\OsdsChecks-mine.log') 'a person'
    Set-Content (Join-Path $Logs 'Earlier\Other-20200101-000000.log') 'other'
    foreach ($N in 1..4) { Set-Content $Log "$N"; (Get-Item $Log).LastWriteTime = ([datetime]'2026-12-23T01:00:00').AddMinutes($N); [void](Save-EarlierLog $Log -Keep 3) }
    $Names = @(Get-ChildItem (Join-Path $Logs 'Earlier') | ForEach-Object { $_.Name })
    Assert-That (($Names -join ' ') -eq 'OsdsChecks-20261223-010200.log OsdsChecks-20261223-010300.log OsdsChecks-20261223-010400.log OsdsChecks-mine.log Other-20200101-000000.log') 'only the newest of this name stay; other files are not touched'
    Set-Content $Log 'live'
    $Open = [IO.File]::Open($Log, 'Open', 'ReadWrite', 'Read')
    $Threw = ''
    try { [void](Save-EarlierLog $Log) } catch { $Threw = $_.Exception.Message } finally { $Open.Dispose() }
    Assert-That ($Threw -match 'another run may still write it' -and (Get-Content $Log) -eq 'live') 'a log that another run writes is not taken away'

    # Slow tests in the fast tier.
    $Line = '[2026.12.23-{0}][ 10]LogAutomationController: {1}: Test {2} Name={{x}} Path={{{3}}}'
    $Run = @(($Line -f '12.30.56:299', 'Display', 'Started.', 'OSDS.A'), ($Line -f '12.31.46:309', 'Display', 'Completed. Result={Success}', 'OSDS.A'),
        ($Line -f '12.31.46:400', 'Display', 'Started.', 'OSDS.B'), ($Line -f '12.32.05:400', 'Display', 'Completed. Result={Success}', 'OSDS.B'),
        ($Line -f '23.59.30:000', 'Display', 'Started.', 'OSDS.C'), 'a line without a time', ($Line -f '23.59.59:500', 'Error', 'Completed. Result={Fail}', 'OSDS.C'),
        ($Line -f '23.59.59:600', 'Display', 'Started.', 'OSDS.Open'))
    $Slow = @(Get-SlowTests $Run)
    Assert-That (($Slow | ForEach-Object { $_.Path }) -join ',' -eq 'OSDS.A,OSDS.C' -and [math]::Abs($Slow[0].Seconds - 50.01) -lt 0.001) 'tests over 20 s are found, slowest first, failed ones too'
    Assert-That (@(Get-SlowTests @('nothing')).Count -eq 0) 'a log without tests has none'
    $Tags = Get-Content (Join-Path $PSScriptRoot '..\Config\Tests\Tags.ini')
    $Five = 'World.Brush.Density', 'World.SeamWeb.OvalSeam', 'World.MarkingsAndPoles', 'World.Tracks.OvalCatchFence', 'World.Tracks.OvalCatchFenceRoads'
    Assert-That (@($Five | Where-Object { $Tags -notcontains "OSDS.$_=[Slow]" }).Count -eq 0) 'the five slowest tests carry the Slow tag'
    $Named = @($Tags | Where-Object { $_ -match '^[^;].*=' })
    Assert-That (@($Named | Group-Object | Where-Object { $_.Count -gt 1 }).Count -eq 0) 'no test is listed twice'

    # The proof of a full run, on a small repository of its own.
    $Repo = Join-Path $Tmp 'repo'; New-Item -ItemType Directory -Force "$Repo\Source", "$Repo\docs" | Out-Null
    function Invoke-Git { & git -C $Repo -c user.name=test -c user.email=test@localhost -c commit.gpgsign=false -c core.autocrlf=false -c core.hooksPath=none @args | Out-Null }
    Invoke-Git init -q
    Set-Content "$Repo\.gitignore" 'Saved/'; Set-Content "$Repo\Source\A.cpp" 'a'; Set-Content "$Repo\README.md" 'r'
    Invoke-Git add -A; Invoke-Git commit -q -m one
    Assert-That ((Get-FullPassProblem $Repo) -match 'no full test run has passed') 'without a full run a release is refused'
    $State = Get-CodeState $Repo
    Assert-That ($State.Commit -match '^[0-9a-f]{40}$' -and $State.Changed.Count -eq 0 -and @(Get-NoProofReasons $State $State).Count -eq 0) 'a clean commit can be proven'
    Write-FullPass $Repo $State.Commit
    Assert-That ((Get-FullPassProblem $Repo) -eq '') 'the tested commit may be released'
    Set-Content "$Repo\README.md" 'r2'; Set-Content "$Repo\docs\x.txt" 'd'
    Assert-That ((Get-FullPassProblem $Repo) -eq '') 'open changes to notes do not matter'
    Invoke-Git add -A; Invoke-Git commit -q -m notes
    Assert-That ((Get-FullPassProblem $Repo) -eq '') 'nor does a later commit of notes'
    Set-Content "$Repo\Source\New file.cpp" 'n'
    Assert-That ((Get-FullPassProblem $Repo) -match 'not committed: Source/New file\.cpp') 'a new source file refuses it'
    Assert-That ((Get-FullPassProblem $Repo -CommitsOnly) -eq '') 'with a finished package only the commits count'
    Assert-That ((Get-NoProofReasons $State (Get-CodeState $Repo)) -join ';' -match 'commit changed.*not committed: Source/New file\.cpp') 'a run during which the commit or a file changed proves nothing'
    Invoke-Git add -A; Invoke-Git commit -q -m code
    Assert-That ((Get-FullPassProblem $Repo -CommitsOnly) -match 'code changed since the full test run.*New file\.cpp') 'a later commit with code refuses it'
    Write-FullPass $Repo ('0' * 40)
    Assert-That ((Get-FullPassProblem $Repo) -match 'cannot be compared') 'a commit that is not here refuses it'
    Set-Content "$Repo\Saved\Checks\full-pass.txt" 'yes'
    Assert-That ((Get-FullPassProblem $Repo) -match 'names no commit') 'a file that names no commit refuses it'
    Assert-That ((Get-NoProofReasons $State $State ([pscustomobject]@{ Stale = $true; Reason = 'old' })) -match 'old build: old') 'a run without a build on an old library proves nothing'
    $Release = Get-Content (Join-Path $PSScriptRoot 'release.ps1') -Raw
    Assert-That ($Release -match 'Get-FullPassProblem \$Root[\s\S]+RELEASE REFUSED[\s\S]+package\.ps1''\) @PackageArgs' -and $Release -match 'NO TEST PROOF') 'release.ps1 asks before it packages; -NoTestProof says so'
    $Check = Get-Content (Join-Path $PSScriptRoot 'check.ps1') -Raw
    Assert-That ($Check -match '\$Whole = \$Tier -eq ''full'' -and \$Filter -eq ''OSDS'' -and -not \$CVars -and -not \$NoViewCheck' -and $Check -match 'viewcheck\.ps1[\s\S]+Write-FullPass') 'check.ps1 writes the proof only for the whole run, after the view check'
    Assert-That ($Check -match 'Get-Content \$Log[\s\S]+finally \{ Exit-HeadlessSlot') 'check.ps1 reads its log before the next run may move it'
    Assert-That ($Check -notmatch 'Remove-Item \$Log' -and $Check -match 'Save-EarlierLog \$Log') 'check.ps1 keeps the earlier log'

    # Video memory.
    $L = '2026/12/21 16:58:57.628, NVIDIA Test, 1.0, 90.00, 90.00, 88.00, 1300, 2100, 57.00, 97, {0}, {1}'
    function New-MemorySum([object[]]$Used, $Total = 8192) {
        $S = @($Used | ForEach-Object { ConvertFrom-GpuPowerLine ($L -f $_, $Total) })
        return Get-GpuPowerSummary (ConvertFrom-GpuPowerLine ($L -f 900, $Total)) $S[-1] $S
    }
    $Sum = New-MemorySum @(3000, 6963, 5000)
    Assert-That ($Sum.memory_peak_mb -eq 6963 -and $Sum.memory_before_mb -eq 900 -and $Sum.verdict -eq 'full') 'the highest reading of the run is the peak'
    $V = Get-GpuMemoryVerdict $Sum 'ultra'
    Assert-That ($V.verdict -eq 'over' -and $V.text -match '^WARNING: video memory peak 6\.8 GB of 8\.0 .*0\.9 GB before the start.* OVER the budget of 6\.7 GB for ultra') '6.8 GB on Ultra is over, with a warning'
    Assert-That ((Get-GpuMemoryVerdict (New-MemorySum @(6860)) 'ultra').verdict -eq 'under' -and (Get-GpuMemoryVerdict (New-MemorySum @(6100)) 'high').verdict -eq 'over') '6.7 GB is allowed on Ultra, 5.8 on High'
    Assert-That ((Get-GpuMemoryVerdict (New-MemorySum @(5300) 6144) 'ultra').verdict -eq 'over') 'a 6 GB card gets the same share, not the same number'
    Assert-That ((Get-GpuMemoryVerdict (New-MemorySum @(7000) 24576) 'ultra').verdict -eq 'over') 'a bigger card does not get a bigger budget'
    Assert-That ((Get-GpuMemoryVerdict (New-MemorySum @(4000)) 'low').verdict -eq 'no-budget') 'Low has a number and no budget'
    Assert-That ((Get-GpuMemoryVerdict (New-MemorySum @('[N/A]')) 'ultra').verdict -eq 'unknown' -and (Get-GpuMemoryVerdict $null 'ultra').text -match 'unknown') 'no reading is unknown, not 0'
    $OldLine = ConvertFrom-GpuPowerLine '2026/12/21 16:58:57.628, NVIDIA Test, 1.0, 90.00, 90.00, 88.00, 1300, 2100, 57.00, 97'
    Assert-That ($OldLine.enforced_limit_w -eq 90 -and $null -eq $OldLine.memory_used_mb) 'a power line from before the memory is still read'

    # The race robot's options (-PrintOnly starts nothing).
    function Get-RobotArgs { $script:Said = (& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'race-robot.ps1') -PrintOnly @args) -join "`n"; return $LASTEXITCODE }
    Assert-That ((Get-RobotArgs) -eq 0 -and $Said -match '^editor\.ps1 -game \| ' -and $Said -notmatch 'ExecCmds') 'race robot: without options the editor build, as before'
    Assert-That ((Get-RobotArgs -CVars 'osds.Vehicle.FarPhysics=0,t.MaxFPS=30') -eq 0 -and $Said -match '\| -ExecCmds=osds\.Vehicle\.FarPhysics 0, t\.MaxFPS 30$') 'race robot: -CVars reach the game as one argument'
    Assert-That ((Get-RobotArgs -GameExe $Packed) -eq 0 -and $Said -match '^\S.*OSDS\.exe -OsdsWorld' -and $Said -match '-unattended$' -and $Said -notmatch '\| -game( |$)') 'race robot: -GameExe starts the package, without -game'
    Assert-That ((Get-RobotArgs -GameExe "$Tmp\none.exe") -eq 2) 'race robot: a package that is not there is no result'
}
finally {
    foreach ($K in $EnvWas.Keys) { [Environment]::SetEnvironmentVariable($K, $EnvWas[$K], 'Process') }
    Remove-Item -LiteralPath $Tmp -Recurse -Force -ErrorAction SilentlyContinue
}
if ($Failed -gt 0) { Write-Host "$Failed build helper test(s) failed."; exit 1 }
Write-Host 'Build helper tests passed.'
exit 0
