param(
    [string]$OutDir = (Join-Path $PSScriptRoot "dist")
)
$ErrorActionPreference = "Stop"
$csc = Join-Path $env:WINDIR "Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if (-not (Test-Path $csc)) { $csc = Join-Path $env:WINDIR "Microsoft.NET\Framework\v4.0.30319\csc.exe" }
if (-not (Test-Path $csc)) { throw "csc.exe not found (.NET Framework 4.x is required to build)" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$exe = Join-Path $OutDir "dsh-blackout.exe"
& $csc /nologo /target:winexe /optimize+ /debug- /platform:anycpu /out:"$exe" (Join-Path $PSScriptRoot "src\Program.cs")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Get-Item $exe | Select-Object FullName, Length
