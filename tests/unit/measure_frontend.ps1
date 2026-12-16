# Runs one command line of nex_frontend_measure (or any program) and prints its standard output,
# then one line with the peak working set and the peak page file use of the process, read after it
# exits. For the peak working set of the code and not of the counting allocator, run
# nex_frontend_measure_timing, which links no allocator.
#
#   .\tests\unit\measure_frontend.ps1 build\clang-cl-release\tests\unit\nex_frontend_measure_timing.exe `
#       many-small-items 20000 7 --phase both
#
# The arguments after the program are its own. -Processes N (before them) runs the command N times, each in a fresh process, and prints one `peak` line after
# each (a fresh process per run, for the timing question of the lexer). The last line of the output
# is `peak process=<i> exit=<code> peak_working_set_bytes=<n> peak_pagefile_bytes=<n> wall_s=<s>`.
# The exit status of the script is that of the last process that failed, or 0.
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position = 0)][string]$Exe,
    [int]$Processes = 1,
    [Parameter(ValueFromRemainingArguments)][string[]]$Arguments = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ProcessMemory {
    [StructLayout(LayoutKind.Sequential)]
    public struct Counters {
        public uint Size;
        public uint PageFaultCount;
        public UIntPtr PeakWorkingSetSize;
        public UIntPtr WorkingSetSize;
        public UIntPtr QuotaPeakPagedPoolUsage;
        public UIntPtr QuotaPagedPoolUsage;
        public UIntPtr QuotaPeakNonPagedPoolUsage;
        public UIntPtr QuotaNonPagedPoolUsage;
        public UIntPtr PagefileUsage;
        public UIntPtr PeakPagefileUsage;
    }
    [DllImport("psapi.dll", SetLastError = true)]
    static extern bool GetProcessMemoryInfo(IntPtr process, out Counters counters, uint size);
    // The counters of a process through a handle that was opened before it exited: the .NET
    // Process properties are empty once the process is gone.
    public static Counters Read(IntPtr process) {
        Counters counters;
        counters.Size = (uint)Marshal.SizeOf(typeof(Counters));
        if (!GetProcessMemoryInfo(process, out counters, counters.Size)) {
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        }
        return counters;
    }
}
'@

# One argument as a Windows command line takes it: quoted when it is empty or holds white space or a
# quote, with the backslashes before a quote doubled. Windows PowerShell 5.1 has no argument list on
# ProcessStartInfo, only the one string.
function ConvertTo-CommandLineArgument([string]$Argument) {
    if ($Argument -ne '' -and $Argument -notmatch '[\s"]') { return $Argument }
    $escaped = $Argument -replace '(\\*)"', '$1$1\"'
    $escaped = $escaped -replace '(\\+)$', '$1$1'
    return '"' + $escaped + '"'
}

$status = 0
for ($index = 1; $index -le $Processes; $index++) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = (Resolve-Path $Exe).Path
    $info.Arguments = ($Arguments | ForEach-Object { ConvertTo-CommandLineArgument $_ }) -join ' '
    $info.RedirectStandardOutput = $true
    $info.UseShellExecute = $false
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $process = [System.Diagnostics.Process]::Start($info)
    $handle = $process.Handle
    $output = $process.StandardOutput.ReadToEnd()
    $process.WaitForExit()
    $clock.Stop()
    $memory = [ProcessMemory]::Read($handle)
    Write-Output $output.TrimEnd()
    Write-Output ('peak process={0} exit={1} peak_working_set_bytes={2} peak_pagefile_bytes={3} wall_s={4}' -f `
        $index, $process.ExitCode, $memory.PeakWorkingSetSize, $memory.PeakPagefileUsage,
        $clock.Elapsed.TotalSeconds.ToString('F3', [System.Globalization.CultureInfo]::InvariantCulture))
    if ($process.ExitCode -ne 0) { $status = $process.ExitCode }
}
exit $status
