param([ValidateSet('preflight', 'build')][string]$Action = 'preflight')
$ErrorActionPreference = 'Stop'
$cache = Join-Path (Split-Path (Split-Path $PSScriptRoot)) '.veyra-build'
$config = Join-Path $cache 'app-224-kbm/CMakeCache.txt'
$entry = Select-String -LiteralPath $config -Pattern '^Python3_EXECUTABLE:[^=]+=(.+)$'
if (-not $entry) { throw "Missing Python interpreter in $config" }
$interpreter = $entry.Matches[0].Groups[1].Value
& $interpreter -B (Join-Path $PSScriptRoot 'kbm-build-local.py') $Action --cache $cache
exit $LASTEXITCODE
