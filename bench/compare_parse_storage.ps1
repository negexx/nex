# Compares two builds of parse_storage_bench by running them alternately, so that a change of the
# machine's load during the measurement falls on both. Each run prints, for every workload, the
# median [min .. max] of its rounds for lex, parser (parse minus lex), destroy and total. This
# script runs the two programs Alternations times each, in the order Before After, then After
# Before, and so on (so keep Alternations even: each program then runs first as often as second),
# and reports for each workload and phase the median of the runs' medians, the lowest and highest
# median, and the change of After against Before ("n/a" when the baseline is not positive).
#
#   .\bench\compare_parse_storage.ps1 -Before C:\x\before.exe -After C:\x\after.exe
#   .\bench\compare_parse_storage.ps1 -Before a.exe -After b.exe -Alternations 10 -Rounds 31 -LogDir logs
#
# A change is "outside the spread" when the two ranges of medians do not overlap: only then does
# it say more than the noise of the machine. Both programs must be built without the counting
# allocator (parse_storage_bench is), on the same preset, and the machine should be otherwise idle.
#
# The script stops with an error, and prints no comparison, when
#   - a run has no row for some phase of some workload (the 'parser' row included);
#   - the two programs, or two runs of one program, do not list the same workloads;
#   - the "check" rows (tokens and nodes of one parse of each workload) are not the same for every
#     run of both programs: the builds were not given the same input, or do not parse alike.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Before,
    [Parameter(Mandatory)][string]$After,
    [int]$Alternations = 10,
    [int]$Rounds = 31,
    [string]$LogDir = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$phases = 'lex', 'parser', 'destroy', 'total'
$row = '^(?<workload>\S+)\s+(?<phase>lex|parser|destroy|total)\s+(?<median>-?\d+\.\d)\s+\[\s*(?<min>-?\d+\.\d)\s*\.\.\s*(?<max>-?\d+\.\d)\s*\]'
$checkRow = '^check\s+(?<workload>\S+)\s+tokens\s+(?<tokens>\d+)\s+nodes\s+(?<nodes>\d+)\s*$'
$invariant = [System.Globalization.CultureInfo]::InvariantCulture

function Get-Median([double[]]$Values) {
    $sorted = $Values | Sort-Object
    $middle = [int][math]::Floor($sorted.Count / 2)
    if ($sorted.Count % 2 -eq 1) { return $sorted[$middle] }
    return ($sorted[$middle - 1] + $sorted[$middle]) / 2.0
}

# "median [lowest .. highest]" of a series, with a point for the decimals whatever the culture is.
function Format-Series([double[]]$Values) {
    $range = $Values | Measure-Object -Minimum -Maximum
    return [string]::Format($invariant, '{0,10:F1} [{1,9:F1} ..{2,9:F1}]', (Get-Median $Values), $range.Minimum, $range.Maximum)
}

# One run of one program: its timing rows, and its check rows as an ordered "workload" -> "tokens N nodes M".
function Invoke-Bench([string]$Program, [string]$Label, [int]$Run) {
    $lines = & $Program $Rounds
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
    if ($LogDir -ne '') {
        New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
        $lines | Set-Content -Path (Join-Path $LogDir ("{0}-{1:00}.log" -f $Label, $Run))
    }
    $timings = @{}
    $checks = [ordered]@{}
    foreach ($line in $lines) {
        if ($line -match $checkRow) {
            $checks[$Matches.workload] = 'tokens {0} nodes {1}' -f $Matches.tokens, $Matches.nodes
        } elseif ($line -match $row) {
            $timings["$($Matches.workload)|$($Matches.phase)"] = [double]::Parse($Matches.median, $invariant)
        }
    }
    if ($checks.Count -eq 0) { throw "$Label run ${Run}: no check rows in the output of $Program" }
    foreach ($workload in $checks.Keys) {
        foreach ($phase in $phases) {
            if (-not $timings.ContainsKey("$workload|$phase")) {
                throw "$Label run ${Run}: the row '$phase' of workload '$workload' is missing in the output of $Program"
            }
        }
    }
    foreach ($key in $timings.Keys) {
        $name = $key.Split('|')[0]
        if (-not $checks.Contains($name)) { throw "$Label run ${Run}: a timing row for '$name', which has no check row" }
    }
    return [pscustomobject]@{ Timings = $timings; Checks = $checks }
}

function Assert-SameChecks($Reference, $Other, [string]$What) {
    $names = @($Reference.Checks.Keys)
    $otherNames = @($Other.Checks.Keys)
    if (($names -join ',') -ne ($otherNames -join ',')) {
        throw "${What}: the workloads differ ('$($names -join ', ')' against '$($otherNames -join ', ')')"
    }
    foreach ($name in $names) {
        if ($Reference.Checks[$name] -ne $Other.Checks[$name]) {
            throw "${What}: workload '$name' parses to '$($Reference.Checks[$name])' in one and '$($Other.Checks[$name])' in the other"
        }
    }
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

$reference = $runs['before'][0]
foreach ($which in 'before', 'after') {
    foreach ($result in $runs[$which]) { Assert-SameChecks $reference $result "the $which runs against the first before run" }
}

function Get-Series($Which, [string]$Workload, [string]$Phase) {
    $medians = @()
    foreach ($result in $runs[$Which]) { $medians += $result.Timings["$Workload|$Phase"] }
    return [double[]]$medians
}

Write-Host ""
Write-Host ("Microseconds per run: median of {0} medians [lowest .. highest median], {1} rounds each" -f $Alternations, $Rounds)
Write-Host ("{0,-22} {1,-8} {2,34} {3,34} {4,9}  {5}" -f 'workload', 'phase', 'before', 'after', 'change', 'outside the spread')
foreach ($workload in $reference.Checks.Keys) {
    foreach ($phase in $phases) {
        $b = Get-Series 'before' $workload $phase
        $a = Get-Series 'after' $workload $phase
        $bm = Get-Median $b
        $am = Get-Median $a
        $range = @{ b = ($b | Measure-Object -Minimum -Maximum); a = ($a | Measure-Object -Minimum -Maximum) }
        $change = if ($bm -gt 0) { [string]::Format($invariant, '{0,8:F1}%', 100.0 * ($am - $bm) / $bm) } else { '     n/a ' }
        $apart = ($range.a.Maximum -lt $range.b.Minimum) -or ($range.a.Minimum -gt $range.b.Maximum)
        Write-Host ("{0,-22} {1,-8} {2,34} {3,34} {4}  {5}" -f $workload, $phase, (Format-Series $b), (Format-Series $a), $change, $(if ($apart) { 'yes' } else { 'no' }))
    }
}
