<#
  The GPU's power state around a speed run (issues #141 and #264). Dot-source this file.

  A laptop GPU can be held far below its normal power (30 W instead of 90 W on the project PC), and the same
  code then runs 2 to 3 times slower. So every speed run keeps, in its folder:
    gpu-power.csv   one nvidia-smi line every 5 s while the game ran
    gpu-power.json  the enforced power limit at the start, at the end and the lowest one seen, the draw and
                    clocks under load, battery and Windows power plan, and the verdict:
                      full          nothing held the GPU back
                      power-capped  the speed is not comparable with other runs
                      unknown       a limit could not be read, or too few samples during the run, so the speed proves
                                    nothing about the GPU
  The verdict never turns a FAIL into a PASS. It says how far the numbers can be trusted.
#>
$script:GpuPowerFields = 'timestamp,name,driver_version,enforced.power.limit,power.default_limit,power.draw,clocks.gr,clocks.max.gr,temperature.gpu,utilization.gpu'
# Capped: the enforced limit is under this share of the GPU's default limit.
$script:GpuPowerMinLimitShare = 0.9
# Under load is this GPU use (percent) or more.
$script:GpuPowerLoadPercent = 85
# Under load the median clock of a full-power run was 1250-1300 of 2100 MHz (docs/release/driving-checklist.md, G4),
# and 770-1000 MHz at 30 W (docs/release/evidence/perf-3.0-183-dlss.md): the line between them is 0.52 (estimate).
$script:GpuPowerMinClockShare = 0.52
# Fewer samples than this during the run (15 s) cannot show that the limit held.
$script:GpuPowerMinSamples = 3

function ConvertFrom-GpuPowerLine([string]$Line) {
    # One csv,noheader,nounits line of nvidia-smi in the order of GpuPowerFields; $null when it is not one.
    # A value the driver does not report ("[N/A]") becomes $null.
    $P = @($Line -split ',' | ForEach-Object { $_.Trim() })
    if ($P.Count -ne 10) { return $null }
    $Num = {
        param($Text)
        $V = 0.0
        if ([double]::TryParse($Text, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$V)) { $V } else { $null }
    }
    [pscustomobject]@{
        time = $P[0]; gpu = $P[1]; driver = $P[2]
        enforced_limit_w = & $Num $P[3]; default_limit_w = & $Num $P[4]; draw_w = & $Num $P[5]
        clock_mhz = & $Num $P[6]; max_clock_mhz = & $Num $P[7]; temperature_c = & $Num $P[8]; use_percent = & $Num $P[9]
    }
}

function Get-GpuPowerSample {
    # The state now, or $null without an NVIDIA GPU. The first GPU counts.
    $Smi = Get-Command nvidia-smi -ErrorAction SilentlyContinue
    if (-not $Smi) { return $null }
    try { $Line = @(& $Smi.Source "--query-gpu=$script:GpuPowerFields" '--format=csv,noheader,nounits')[0] } catch { return $null }
    if (-not $Line) { return $null }
    return ConvertFrom-GpuPowerLine $Line
}

function Get-MedianValue([double[]]$Values) {
    if (-not $Values -or $Values.Count -eq 0) { return $null }
    $S = @($Values | Sort-Object)
    return $S[[int][math]::Floor(($S.Count - 1) / 2)]
}

function Get-GpuPowerSummary {
    # The verdict from the samples (start, during, end). Needs no GPU, so the helper tests call it.
    param($Start, $End, [object[]]$During = @(), [bool]$OnBattery = $false)
    $During = @($During | Where-Object { $_ })
    $All = @(@($Start) + $During + @($End) | Where-Object { $_ })
    $Limits = @($All | Where-Object { $null -ne $_.enforced_limit_w } | ForEach-Object { $_.enforced_limit_w })
    $Default = @($All | Where-Object { $null -ne $_.default_limit_w } | ForEach-Object { $_.default_limit_w }) | Select-Object -First 1
    $Load = @($During | Where-Object { $_.use_percent -ge $script:GpuPowerLoadPercent -and $_.clock_mhz -gt 0 -and $_.max_clock_mhz -gt 0 })
    $Clock = Get-MedianValue @($Load | ForEach-Object { $_.clock_mhz })
    $Lowest = if ($Limits.Count) { ($Limits | Measure-Object -Minimum).Minimum } else { $null }
    $Why = @(
        if ($OnBattery) { 'the PC ran on battery' }
        if ($null -ne $Lowest -and $Default -gt 0 -and $Lowest -lt $script:GpuPowerMinLimitShare * $Default) { "enforced limit $Lowest W, default $Default W" }
        # Three samples (15 s) under load, so that one odd reading does not decide.
        if ($Load.Count -ge 3 -and $Clock -lt $script:GpuPowerMinClockShare * $Load[0].max_clock_mhz) { "median clock under load $Clock of $($Load[0].max_clock_mhz) MHz" }
    )
    # "full" needs proof: a limit at both ends, the default limit to compare it with, and samples while the game ran.
    $Seen = @($During | Where-Object { $null -ne $_.enforced_limit_w }).Count
    $Unproven = @(
        if (-not $Start -or -not $End -or $null -eq $Start.enforced_limit_w -or $null -eq $End.enforced_limit_w) { 'the enforced power limit was not read at the start and at the end' }
        if (-not ($Default -gt 0)) { "the GPU's default limit was not read" }
        if ($Seen -lt $script:GpuPowerMinSamples) { "only $Seen samples of the limit during the run (needs $script:GpuPowerMinSamples)" }
    )
    $Verdict = if ($Why.Count) { 'power-capped' } elseif ($Unproven.Count) { 'unknown' } else { 'full' }
    if ($Verdict -eq 'unknown') { $Why = $Unproven }
    [pscustomobject]@{
        verdict = $Verdict; why = ($Why -join '; ')
        enforced_limit_start_w = $(if ($Start) { $Start.enforced_limit_w }); enforced_limit_end_w = $(if ($End) { $End.enforced_limit_w })
        enforced_limit_lowest_w = $Lowest; default_limit_w = $Default
        run_samples = $Seen; load_samples = $Load.Count; load_clock_median_mhz = $Clock
        load_draw_median_w = (Get-MedianValue @($Load | Where-Object { $null -ne $_.draw_w } | ForEach-Object { $_.draw_w }))
        on_battery = $OnBattery; start = $Start; end = $End
    }
}

function Test-OnBattery {
    # BatteryStatus 1: discharging. No battery (a desktop): false.
    return @(Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue | Where-Object { $_.BatteryStatus -eq 1 }).Count -gt 0
}

function Start-GpuPowerLog([string]$RunDir) {
    # Call after the GPU lock is taken and before the game starts. One nvidia-smi process samples every 5 s.
    New-Item -ItemType Directory -Force $RunDir | Out-Null
    $Log = [pscustomobject]@{ Dir = $RunDir; Csv = (Join-Path $RunDir 'gpu-power.csv'); Start = (Get-GpuPowerSample); Battery = (Test-OnBattery); Process = $null }
    if ($Log.Start) {
        try {
            $Log.Process = Start-Process -FilePath (Get-Command nvidia-smi).Source -PassThru -WindowStyle Hidden -RedirectStandardOutput $Log.Csv `
                -ArgumentList "--query-gpu=$script:GpuPowerFields", '--format=csv,noheader,nounits', '-l', '5'
        } catch { Write-Host "WARNING: no GPU power samples during the run: $_" }
    }
    return $Log
}

function Stop-GpuPowerLog($Log) {
    # Stops the sampler, writes gpu-power.json and returns the summary. Never throws: it runs in a finally block.
    try {
        $End = Get-GpuPowerSample
        if ($Log.Process) {
            if (-not $Log.Process.HasExited) { $Log.Process.Kill(); [void]$Log.Process.WaitForExit(5000) }
        }
        $During = @(if (Test-Path -LiteralPath $Log.Csv) { Get-Content -LiteralPath $Log.Csv | ForEach-Object { ConvertFrom-GpuPowerLine $_ } })
        $Sum = Get-GpuPowerSummary -Start $Log.Start -End $End -During $During -OnBattery ($Log.Battery -or (Test-OnBattery))
        $Plan = "$(& powercfg /getactivescheme 2>$null)"
        $Sum | Add-Member -NotePropertyName power_plan -NotePropertyValue $(if ($Plan -match '\(([^)]+)\)\s*$') { $Matches[1] } else { '' })
        $Sum | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $Log.Dir 'gpu-power.json')
        return $Sum
    } catch {
        Write-Host "WARNING: the GPU power state was not saved: $_"
        return [pscustomobject]@{ verdict = 'unknown'; why = "not saved: $_"; enforced_limit_start_w = $null; enforced_limit_end_w = $null; enforced_limit_lowest_w = $null }
    }
}

function Get-GpuPowerText($Sum) {
    # One line for a report.
    if (-not $Sum) { return 'GPU power limit not recorded: speed not comparable' }
    $Watts = { param($W) if ($null -eq $W) { '?' } else { "$W" } }
    $Text = "GPU limit $(& $Watts $Sum.enforced_limit_start_w) W at the start, $(& $Watts $Sum.enforced_limit_end_w) W at the end, lowest $(& $Watts $Sum.enforced_limit_lowest_w) W"
    if ($Sum.verdict -ne 'full') { $Text += " - $($Sum.verdict.ToUpper()), speed not comparable ($($Sum.why))" }
    return $Text
}
