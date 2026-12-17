param(
    [string]$OutDir = (Join-Path $PSScriptRoot "dist")
)
$ErrorActionPreference = "Stop"

# Locate MSVC via vswhere (Build Tools / Visual Studio).
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = $null
if (Test-Path $vswhere) { $vsPath = (& $vswhere -latest -products * -property installationPath | Select-Object -First 1) }
if (-not $vsPath) {
    foreach ($cand in @("E:\vs c++\bentichanpin", "$env:ProgramFiles\Microsoft Visual Studio\2022\BuildTools", "$env:ProgramFiles\Microsoft Visual Studio\2022\Community")) {
        if (Test-Path (Join-Path $cand "VC\Auxiliary\Build\vcvars64.bat")) { $vsPath = $cand; break }
    }
}
if (-not $vsPath) { throw "MSVC Build Tools not found. Install the C++ desktop workload (MSVC v143 + Windows SDK)." }
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found under $vsPath" }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$src = Join-Path $PSScriptRoot "src\dsh-blackout.c"
$obj = Join-Path $OutDir "dsh-blackout.obj"
$exe = Join-Path $OutDir "dsh-blackout.exe"
if (Test-Path $exe) { Remove-Item $exe -Force }

# No CRT: custom entry point, no default libraries, only kernel32/user32/gdi32 imports.
$clArgs = '/nologo /c /O1 /Os /GS- /Zl /DUNICODE /D_UNICODE /Fo"' + $obj + '" "' + $src + '"'
$linkArgs = '/nologo /SUBSYSTEM:WINDOWS /ENTRY:EntryPoint /NODEFAULTLIB /OPT:REF /OPT:ICF /OUT:"' + $exe + '" "' + $obj + '" kernel32.lib user32.lib gdi32.lib ole32.lib oleaut32.lib wbemuuid.lib'
$cmdLine = 'call "' + $vcvars + '" >nul && cl ' + $clArgs + ' && link ' + $linkArgs
cmd /c $cmdLine
if ($LASTEXITCODE -ne 0) { throw "build failed with exit code $LASTEXITCODE" }
Remove-Item $obj -Force -ErrorAction SilentlyContinue
Get-Item $exe | Select-Object FullName, Length
