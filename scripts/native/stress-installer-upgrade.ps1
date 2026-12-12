# Repeats the one scenario of verify-installer.ps1 that has failed intermittently: a silent upgrade while the installed Craft is running.
#
#   . .\scripts\native\stress-installer-upgrade.ps1 [-Iterations 10] [-Msi <Craft-x.y.z-windows-x64.msi>]
#
# Each round installs the MSI into D:\CraftNative\temp\install-stress\Craft, starts the installed Craft and waits for its window and a few seconds more,
# upgrades it silently with a higher-version MSI, and then checks what verify-installer.ps1 checks: the old Craft process has exited within 15 s of the
# upgrade finishing, and no rollback (*.rbf) file is left in the install folder. The round ends with a silent uninstall. Whenever a round fails, its
# msiexec logs and the state of the old process (alive, responding, command line, its threads' wait reasons) are copied to the evidence folder.
# Like verify-installer.ps1 it runs without elevation and refuses to start if Craft is already installed for this user.

[CmdletBinding()]
param(
  [int]$Iterations = 10,
  [double]$SettleSeconds = 3,   # how long after its window appears the installed Craft is left before the upgrade (verify-installer.ps1 uses 3)
  [string]$Msi,
  [string]$Evidence
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'windows-env.ps1') | Out-Null
if (-not $Msi) { $Msi = (Get-ChildItem (Join-Path $env:CRAFT_BUILD_ROOT 'windows-package\packages') -Filter 'Craft-*-windows-x64.msi' | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName }
if (-not $Msi -or -not (Test-Path $Msi)) { throw 'No MSI found (run build-installer.ps1).' }
$Msi = (Resolve-Path $Msi).Path
$work = Join-Path $env:CRAFT_HEAVY_ROOT 'temp\install-stress'
$installDir = Join-Path $work 'Craft'
if (-not $Evidence) { $Evidence = Join-Path $work 'evidence' }
$layout = Join-Path $env:CRAFT_STAGING_ROOT 'Craft-install'

function Get-CraftEntries {
  $roots = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall', 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall', 'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall'
  @($roots | ForEach-Object { Get-ChildItem $_ -ErrorAction SilentlyContinue } | Where-Object { (Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue).DisplayName -eq 'Craft' })
}
if ((Get-CraftEntries).Count -gt 0) { throw 'Craft is already installed for this user. Uninstall it first; this script will not touch a real installation.' }
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work, $Evidence | Out-Null

function Invoke-Msi([string[]]$arguments, [string]$log) {
  (Start-Process msiexec.exe -ArgumentList (@('/qn', '/norestart', '/l*v', "`"$log`"") + $arguments) -Wait -PassThru).ExitCode
}
function Start-InstalledCraft {
  $app = Start-Process (Join-Path $installDir 'Craft.exe') -PassThru
  for ($i = 0; $i -lt 60 -and [int64]$app.MainWindowHandle -eq 0 -and -not $app.HasExited; $i++) { Start-Sleep -Milliseconds 500; $app.Refresh() }
  if ($SettleSeconds -gt 0) { Start-Sleep -Milliseconds ([int]($SettleSeconds * 1000)) }
  $app
}

# the higher-version MSI, with a Craft.exe that differs, built as verify-installer.ps1 builds it
$msiVersion = [regex]::Match((Split-Path $Msi -Leaf), 'Craft-(\d+\.\d+\.\d+)-').Groups[1].Value
$vp = $msiVersion.Split('.'); $upgradeVersion = "$($vp[0]).$($vp[1]).$([int]$vp[2] + 1)"
$changed = Join-Path $work 'layout-changed'
& robocopy $layout $changed /E /NFL /NDL /NJH /NJS /NP | Out-Null
$stream = [IO.File]::Open((Join-Path $changed 'Craft.exe'), 'Append'); $stream.WriteByte(0); $stream.Close()
$upgradeMsi = & (Join-Path $PSScriptRoot 'build-installer.ps1') -InstallDir $changed -Version $upgradeVersion -OutDir (Join-Path $work 'upgrade') | Select-Object -Last 1
Remove-Item $changed -Recurse -Force

# A long run is kept awake (a sleep part-way stalls it for hours): Windows is asked not to sleep while the rounds run and is told it may again at the end.
Add-Type -Namespace Craft -Name PowerStress -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll")]
public static extern uint SetThreadExecutionState(uint flags);
'@
[void][Craft.PowerStress]::SetThreadExecutionState([uint32]2147483649)  # ES_CONTINUOUS | ES_SYSTEM_REQUIRED

$failed = 0
try {
for ($round = 1; $round -le $Iterations; $round++) {
  $tag = "round$round"
  $installLog = Join-Path $work "$tag-install.log"; $upgradeLog = Join-Path $work "$tag-upgrade.log"; $uninstallLog = Join-Path $work "$tag-uninstall.log"
  $problems = @()
  $code = Invoke-Msi @('/i', "`"$Msi`"", "INSTALLFOLDER=`"$installDir`"") $installLog
  if ($code -ne 0) { $problems += "install exit $code" }
  $app = Start-InstalledCraft
  if ($app.HasExited) { $problems += 'Craft did not stay running before the upgrade' }
  $stamp = Get-Date
  $code = Invoke-Msi @('/i', "`"$upgradeMsi`"", "INSTALLFOLDER=`"$installDir`"") $upgradeLog
  if ($code -ne 0) { $problems += "upgrade exit $code" }
  $finishedAt = Get-Date
  $state = ''
  if (-not $app.HasExited) {
    $app.Refresh()
    $cim = Get-CimInstance Win32_Process -Filter "ProcessId=$($app.Id)" -ErrorAction SilentlyContinue
    $waits = @(Get-Process -Id $app.Id -ErrorAction SilentlyContinue | ForEach-Object { $_.Threads } | Group-Object { "$($_.ThreadState)/$($_.WaitReason)" } | ForEach-Object { "$($_.Name) x$($_.Count)" })
    $state = "alive $([int](($finishedAt - $stamp).TotalSeconds)) s into the upgrade; responding=$($app.Responding); window=$([int64]$app.MainWindowHandle); command line: $($cim.CommandLine); threads: $($waits -join ', ')"
  }
  $closed = $app.WaitForExit(15000)
  if (-not $closed) { $problems += "the old Craft was still running 15 s after the upgrade finished ($state)" }
  elseif ($state) { $problems += "the old Craft was still running when the upgrade finished but exited within 15 s ($state)" }
  $rbf = @(Get-ChildItem $installDir -Filter '*.rbf' -Force -ErrorAction SilentlyContinue).Count
  if ($rbf -gt 0) { $problems += "$rbf rollback file(s) left in the install folder" }
  # the round ends with an uninstall (the process, if it is still alive, is stopped first so that the folder can go)
  Get-Process Craft -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($installDir, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
  $code = Invoke-Msi @('/x', "`"$upgradeMsi`"") $uninstallLog
  if ($code -ne 0) { $problems += "uninstall exit $code" }
  if (Test-Path $installDir) { $problems += "the install folder is not gone ($(@(Get-ChildItem $installDir -Recurse -Force -File -ErrorAction SilentlyContinue).Count) files left)"; Remove-Item $installDir -Recurse -Force -ErrorAction SilentlyContinue }
  if ($problems.Count) {
    $failed++
    Write-Host ("  round {0}: FAIL {1}" -f $round, ($problems -join '; ')) -ForegroundColor Red
    foreach ($log in $installLog, $upgradeLog, $uninstallLog) { if (Test-Path $log) { Copy-Item $log (Join-Path $Evidence (Split-Path $log -Leaf)) -Force } }
    Set-Content (Join-Path $Evidence "$tag-problems.txt") ($problems -join "`n")
  } else {
    Write-Host ("  round {0}: ok" -f $round)
  }
  if ((Get-CraftEntries).Count -gt 0) { throw "Craft is still installed after round $round; stopping." }
}
} finally {
  [void][Craft.PowerStress]::SetThreadExecutionState([uint32]2147483648)
}
Write-Host ("`n{0} of {1} round(s) failed. Evidence: {2}" -f $failed, $Iterations, $Evidence)
exit ([int]($failed -gt 0))
