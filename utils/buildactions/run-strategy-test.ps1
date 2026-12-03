param([Parameter(Mandatory=$true)][string]$RuntimeDir)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$runtime = (Resolve-Path -LiteralPath $RuntimeDir).Path
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw 'vswhere.exe not found' }
$install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if ($LASTEXITCODE -ne 0 -or -not $install) { throw 'Visual C++ build tools not found' }
$devcmd = Join-Path $install 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path -LiteralPath $devcmd)) { throw 'VsDevCmd.bat not found' }
$temp = Join-Path ([System.IO.Path]::GetTempPath()) ('antizapret-strategy-test-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $temp | Out-Null
try {
    $bat = Join-Path $temp 'run.cmd'
    $test = Join-Path $root 'tests\strategy_bat_parser_test.cpp'
    $parser = Join-Path $root 'source\AntiZapret\zapret\strategy_bat_parser.cpp'
    $include = Join-Path $root 'source\AntiZapret'
    $body = @"
@echo off
chcp 65001 >nul
call "$devcmd" -arch=x86 >nul
if errorlevel 1 exit /b 1
cd /d "$temp"
cl /nologo /std:c++17 /EHsc /utf-8 /I"$include" "$test" "$parser" /Fe:"$temp\strategy_test.exe"
if errorlevel 1 exit /b 1
"$temp\strategy_test.exe" "$temp\test-data" "$runtime"
exit /b %errorlevel%
"@
    [IO.File]::WriteAllText($bat, $body, (New-Object System.Text.UTF8Encoding($false)))
    & cmd.exe /d /c $bat
    if ($LASTEXITCODE -ne 0) { throw "Strategy parser regression test failed: $LASTEXITCODE" }
} finally { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }
