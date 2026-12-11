# Idempotent: (re)apply one or more names TSVs (rva<TAB>kind<TAB>name<TAB>source) to a
# Ghidra project with ApplyNames.java. Produce the TSV with
# `uv run tools/s2_re.py export-names --out names.tsv`.
#
# Requires a Ghidra 12.2+ install and JDK 25+ (on PATH or JAVA_HOME); nothing here
# hardcodes a JDK or Ghidra location. The named project must not be busy (a decompile
# run holding it fails the import).
#
# Example:
#   .\apply_names.ps1 -ProjectDir C:\ghidra\s2 -NamesTsv .\names.tsv
param(
    [Parameter(Mandatory = $true)][string]$ProjectDir,
    [string]$ProjectName = 's2',
    [string]$Program = 's2.exe',
    [string[]]$NamesTsv = @(),
    [string]$SummaryOut = '',
    [string]$GhidraHome = $env:GHIDRA_HOME,
    [string]$MaxMem = '24G'
)
$ErrorActionPreference = 'Stop'

if (-not $GhidraHome) {
    $candidates = Get-ChildItem -Path (Join-Path $HOME 'Documents') -Directory -Filter 'ghidra_*' -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending
    if ($candidates) { $GhidraHome = $candidates[0].FullName }
}
if (-not $GhidraHome) { throw 'Ghidra not found: pass -GhidraHome or set GHIDRA_HOME' }
$headless = Join-Path $GhidraHome 'support\analyzeHeadless.bat'
if (-not (Test-Path $headless)) { throw "analyzeHeadless.bat not found under $GhidraHome" }
if (-not $env:JAVA_HOME) { Write-Warning 'JAVA_HOME is not set; falling back to PATH java (Ghidra 12.2 needs JDK 25+)' }

if ($NamesTsv.Count -eq 0) { $NamesTsv = @(Join-Path $PSScriptRoot 'static_names.tsv') }
foreach ($tsv in $NamesTsv) { if (-not (Test-Path $tsv)) { throw "names TSV not found: $tsv" } }
if (-not $SummaryOut) { $SummaryOut = Join-Path $ProjectDir 'apply_names_summary.txt' }
$log = Join-Path $ProjectDir 'apply_names.log'
$env:GHIDRA_HEADLESS_MAXMEM = $MaxMem

$headlessArgs = @($ProjectDir, $ProjectName, '-process', $Program, '-noanalysis',
                  '-scriptPath', $PSScriptRoot, '-postScript', 'ApplyNames.java', $SummaryOut) + $NamesTsv
& $headless @headlessArgs *> $log
$code = $LASTEXITCODE
Select-String -Path $log -Pattern 'ApplyNames.java>|ERROR|Exception' | ForEach-Object { $_.Line }
exit $code
