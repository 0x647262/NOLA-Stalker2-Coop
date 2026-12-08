param([Parameter(ValueFromRemainingArguments = $true)]$Rest)
$ErrorActionPreference = 'Stop'
$script = Join-Path (Split-Path -Parent $PSScriptRoot) 'tests\run_tests.py'
& uv run --no-project python -I $script @Rest
exit $LASTEXITCODE
