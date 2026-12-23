# Three launches, then the median of each cell. Words are filters on "group/case/variant"; all must occur, "a|b" is either.
#   run.ps1                      everything
#   run.ps1 find/ needle8        some of it
# TB_CPU: logical CPU to pin to (4). TB_ROUNDS: at most this many rounds per cell.
$here = $PSScriptRoot
$name = if ($args) { ($args -join '_') -replace '[^\w]+', '-' } else { 'full' }
1..3 | ForEach-Object {
    & "$here\textbench.exe" bench @args | Set-Content "$here\$name.$_.csv"
    if ($LASTEXITCODE) { throw "launch $_ failed" }
}
node "$here\table.mjs" "$here\$name" | Set-Content "$here\$name.txt"
"wrote $here\$name.txt"
