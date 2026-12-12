<#
Step 096: the controlled performance campaign. Runs `master_campaign_case` (one case, one fresh process per run) for the baseline build and the final build, alternating the two in each round so that
drift in the machine hits both, and writes one JSON line per run to the raw file, with what only a parent can read: the process's total processor time, its child processes, and its GPU counters
(dedicated GPU memory and engine utilisation of the process, polled while it runs).

  powershell -File scripts\native\master\run_campaign.ps1 -BaselineExe <exe> -FinalExe <exe> -Runs 10 -Raw <file.jsonl> [-Cases box,wavy-plate,...]

Reproduce: build `master_campaign_case` at the baseline commit and at the head (the same source file, tests/master_campaign_case.cpp), run this script, then
  python scripts\native\master\summarize_campaign.py <file.jsonl>
#>
param(
  [Parameter(Mandatory = $true)][string]$BaselineExe,
  [Parameter(Mandatory = $true)][string]$FinalExe,
  [int]$Runs = 10,
  [Parameter(Mandatory = $true)][string]$Raw,
  [string[]]$Cases = @("box", "frustum-turned", "frustum-12k", "spool", "wavy-plate", "knife-edge-lens", "block-three-piece", "cup-refusal", "block-timeout"),
  [int]$TimeoutBudgetMs = 1500
)
$ErrorActionPreference = "Stop"
$Cases = @($Cases | ForEach-Object { $_ -split "," } | Where-Object { $_ })   # a comma list given with -File arrives as one string
$builds = @(@{ tag = "baseline"; exe = $BaselineExe }, @{ tag = "final"; exe = $FinalExe })
New-Item -ItemType File -Force -Path $Raw | Out-Null
$machine = "{0}; {1} logical processors; {2:N0} MiB RAM" -f (Get-CimInstance Win32_Processor | Select-Object -First 1 -ExpandProperty Name), [Environment]::ProcessorCount, ((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1MB)
Add-Content -Path $Raw -Value (@{ kind = "campaign"; started = (Get-Date).ToString("s"); machine = $machine; baseline = $BaselineExe; final = $FinalExe; runs = $Runs } | ConvertTo-Json -Compress)

function Invoke-Run($case, $tag, $exe, $round) {
  $budget = if ($case -eq "block-timeout") { $TimeoutBudgetMs } else { 0 }
  $out = [IO.Path]::GetTempFileName()
  $psi = @{ FilePath = $exe; ArgumentList = @($case) + $(if ($budget -gt 0) { @("$budget") } else { @() }); RedirectStandardOutput = $out; PassThru = $true; WindowStyle = "Hidden" }
  $p = Start-Process @psi
  $procId = $p.Id
  $gpuMem = 0.0; $gpuEng = 0.0; $children = 0; $reads = 0
  while (-not $p.HasExited) {
    try {
      $g = Get-Counter -Counter "\GPU Process Memory(pid_${procId}_*)\Dedicated Usage" -ErrorAction Stop
      foreach ($s in $g.CounterSamples) { if ($s.CookedValue -gt $gpuMem) { $gpuMem = $s.CookedValue } }
      $e = Get-Counter -Counter "\GPU Engine(pid_${procId}_*)\Utilization Percentage" -ErrorAction Stop
      $sum = ($e.CounterSamples | Measure-Object CookedValue -Sum).Sum
      if ($sum -gt $gpuEng) { $gpuEng = $sum }
      $reads++
    } catch { }
    try { $n = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$procId" -ErrorAction Stop).Count; if ($n -gt $children) { $children = $n } } catch { }
    Start-Sleep -Milliseconds 100
  }
  $p.WaitForExit()
  $totalCpu = $p.TotalProcessorTime.TotalSeconds
  $line = (Get-Content $out -ErrorAction SilentlyContinue | Where-Object { $_ -like "{*" } | Select-Object -First 1)
  Remove-Item $out -ErrorAction SilentlyContinue
  if (-not $line) { $line = '{"case":"' + $case + '","outcome":"other:no output (exit ' + $p.ExitCode + ')"}' }
  $obj = $line | ConvertFrom-Json
  $obj | Add-Member -NotePropertyName build -NotePropertyValue $tag -Force
  $obj | Add-Member -NotePropertyName round -NotePropertyValue $round -Force
  $obj | Add-Member -NotePropertyName exitCode -NotePropertyValue $p.ExitCode -Force
  $obj | Add-Member -NotePropertyName processCpuS -NotePropertyValue ([math]::Round($totalCpu, 3)) -Force
  $obj | Add-Member -NotePropertyName childProcessesMax -NotePropertyValue $children -Force
  $obj | Add-Member -NotePropertyName gpuDedicatedMaxBytes -NotePropertyValue $gpuMem -Force
  $obj | Add-Member -NotePropertyName gpuCounterReads -NotePropertyValue $reads -Force
  $obj | Add-Member -NotePropertyName gpuEngineUtilMaxPct -NotePropertyValue ([math]::Round($gpuEng, 2)) -Force
  Add-Content -Path $Raw -Value ($obj | ConvertTo-Json -Compress -Depth 6)
}

foreach ($case in $Cases) {
  for ($round = 1; $round -le $Runs; $round++) {
    foreach ($b in $builds) {
      if ($case -eq "block-timeout" -and $b.tag -eq "baseline") { continue }   # the baseline has no job deadline: nothing to compare
      Invoke-Run $case $b.tag $b.exe $round
    }
  }
  Write-Host "done $case"
}
