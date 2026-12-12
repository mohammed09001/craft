# Runs ctest on the native build while keeping the machine awake.
#
# A long run (the full suite is 1.5 hours, the fixtures alone 1 hour) loses its result when the machine sleeps part-way: ctest's TIMEOUT counts wall-clock time, so a test that was
# running when the machine slept is reported as "Timeout" for the whole length of the sleep (a 10-hour "timeout" of a one-minute test was seen) and writes no report.
# This script asks Windows not to sleep while it runs (SetThreadExecutionState, ES_CONTINUOUS | ES_SYSTEM_REQUIRED; the display may still turn off) and gives the request back when
# ctest ends, however it ends.
#
#   . .\scripts\native\run-tests-awake.ps1                              the whole suite
#   . .\scripts\native\run-tests-awake.ps1 -Regex '^tst_master_fixtures$' -FixtureReport D:\CraftNative\logs\mm-v3\fix.json
#
# Parameters: -Regex selects tests as ctest -R does; -FixtureReport sets CRAFT_FIXTURE_REPORT (the fixture suite writes its per-fixture json there);
# -Log is a file that receives ctest's output (it is also shown); extra ctest arguments may follow.

[CmdletBinding()]
param(
  [string]$Regex,
  [string]$FixtureReport,
  [string]$Log,
  [Parameter(ValueFromRemainingArguments = $true)] [string[]]$CtestArgs
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'windows-env.ps1') | Out-Null
$native = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')) 'native'

Add-Type -Namespace Craft -Name Power -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll")]
public static extern uint SetThreadExecutionState(uint flags);
'@
$ES_CONTINUOUS = [uint32]2147483648
$ES_SYSTEM_REQUIRED = [uint32]1

if ($FixtureReport) { $env:CRAFT_FIXTURE_REPORT = $FixtureReport }
$arguments = @('--preset', 'windows-release', '--output-on-failure')
if ($Regex) { $arguments += @('-R', $Regex) }
if ($CtestArgs) { $arguments += $CtestArgs }

Push-Location $native
try {
  [void][Craft.Power]::SetThreadExecutionState($ES_CONTINUOUS -bor $ES_SYSTEM_REQUIRED)
  if ($Log) {
    & ctest @arguments 2>&1 | Tee-Object -FilePath $Log
  } else {
    & ctest @arguments
  }
  $code = $LASTEXITCODE
} finally {
  [void][Craft.Power]::SetThreadExecutionState($ES_CONTINUOUS)  # sleep is allowed again
  Pop-Location
}
exit $code
