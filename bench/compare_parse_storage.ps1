# Compares two builds of parse_storage_bench by running them alternately, so that a change of the
# machine's load during the measurement falls on both. Each run prints, for every workload, the
# median [min .. max] of its rounds for lex, parser (parse minus lex), destroy and total. This
# script runs the two programs Alternations times each, in the order Before After, then After
# Before, and so on, and reports for each workload and phase the median of the runs' medians, the
# lowest and highest median, and the change of After against Before.
#
#   .\bench\compare_parse_storage.ps1 -Before C:\x\before.exe -After C:\x\after.exe
#   .\bench\compare_parse_storage.ps1 -Before a.exe -After b.exe -Alternations 9 -Rounds 31 -LogDir logs
#
# A change is "outside the spread" when the two ranges of medians do not overlap: only then does
# it say more than the noise of the machine. Both programs must be built without the counting
# allocator (parse_storage_bench is), on the same preset, and the machine should be otherwise idle.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Before,
    [Parameter(Mandatory)][string]$After,
    [int]$Alternations = 9,
    [int]$Rounds = 31,
    [string]$LogDir = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$row = '^(?<workload>\S+)\s+(?<phase>lex|parser|destroy|total)\s+(?<median>-?\d+\.\d)\s+\[\s*(?<min>-?\d+\.\d)\s*\.\.\s*(?<max>-?\d+\.\d)\s*\]'
$invariant = [System.Globalization.CultureInfo]::InvariantCulture

# "median [lowest .. highest]" of a series, with a point for the decimals whatever the culture is.
function Format-Series([double[]]$Values) {
    $range = $Values | Measure-Object -Minimum -Maximum
    return [string]::Format($invariant, '{0,10:F1} [{1,9:F1} ..{2,9:F1}]', (Get-Median $Values), $range.Minimum, $range.Maximum)
}

function Get-Median([double[]]$Values) {
    $sorted = $Values | Sort-Object
    $middle = [int][math]::Floor($sorted.Count / 2)
    if ($sorted.Count % 2 -eq 1) { return $sorted[$middle] }
    return ($sorted[$middle - 1] + $sorted[$middle]) / 2.0
}

# One run of one program: a hashtable of "workload|phase" -> median, and the workload order.
function Invoke-Bench([string]$Program, [string]$Label, [int]$Run) {
    $lines = & $Program $Rounds
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
    if ($LogDir -ne '') {
        New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
        $lines | Set-Content -Path (Join-Path $LogDir ("{0}-{1:00}.log" -f $Label, $Run))
    }
    $found = @()
    foreach ($line in $lines) {
        if ($line -match $row) {
            $found += [pscustomobject]@{
                Workload = $Matches.workload
                Phase    = $Matches.phase
                Median   = [double]::Parse($Matches.median, $invariant)
                Min      = [double]::Parse($Matches.min, $invariant)
                Max      = [double]::Parse($Matches.max, $invariant)
            }
        }
    }
    if ($found.Count -eq 0) { throw "no timing rows in the output of $Program" }
    return $found
}

$runs = @{ before = @(); after = @() }
for ($run = 1; $run -le $Alternations; $run++) {
    $order = if ($run % 2 -eq 1) { @('before', 'after') } else { @('after', 'before') }
    foreach ($which in $order) {
        $program = if ($which -eq 'before') { $Before } else { $After }
        Write-Host ("run {0}/{1}: {2}" -f $run, $Alternations, $which)
        $runs[$which] += , (Invoke-Bench -Program $program -Label $which -Run $run)
    }
}

function Get-Series($Which, $Workload, $Phase) {
    $medians = @()
    foreach ($result in $runs[$Which]) {
        $medians += ($result | Where-Object { $_.Workload -eq $Workload -and $_.Phase -eq $Phase }).Median
    }
    return [double[]]$medians
}

$workloads = $runs['before'][0] | ForEach-Object { $_.Workload } | Select-Object -Unique
Write-Host ""
Write-Host ("Microseconds per run: median of {0} medians [lowest .. highest median], {1} rounds each" -f $Alternations, $Rounds)
Write-Host ("{0,-22} {1,-8} {2,34} {3,34} {4,9}  {5}" -f 'workload', 'phase', 'before', 'after', 'change', 'outside the spread')
foreach ($workload in $workloads) {
    foreach ($phase in 'lex', 'parser', 'destroy', 'total') {
        $b = Get-Series 'before' $workload $phase
        $a = Get-Series 'after' $workload $phase
        $bm = Get-Median $b
        $am = Get-Median $a
        $bs = Format-Series $b
        $as = Format-Series $a
        $change = if ($bm -gt 0) { 100.0 * ($am - $bm) / $bm } else { 0.0 }
        $apart = (($a | Measure-Object -Maximum).Maximum -lt ($b | Measure-Object -Minimum).Minimum) -or
                 (($a | Measure-Object -Minimum).Minimum -gt ($b | Measure-Object -Maximum).Maximum)
        $percent = [string]::Format($invariant, '{0,8:F1}', $change)
        Write-Host ("{0,-22} {1,-8} {2,34} {3,34} {4}%  {5}" -f $workload, $phase, $bs, $as, $percent, $(if ($apart) { 'yes' } else { 'no' }))
    }
}
