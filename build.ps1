# Builds the release: release\QuantumLeagueLocal\ and release\QuantumLeagueLocal-<version>.zip
#
#   powershell -ExecutionPolicy Bypass -File build.ps1 [-Version 1.0.0] [-SkipQlhost]
#
# Needs:
#   - Windows with .NET Framework 4.x (its C# compiler builds the launcher; nothing to install)
#   - Visual Studio Build Tools with the C++ workload (builds qlhost.dll), unless -SkipQlhost
#     and qlhost\bin\qlhost.dll already exists
#   - UE4SS v3.0.1 unpacked into third_party\ue4ss (see third_party\README.md)
param(
    [string]$Version = '1.0.0',
    [switch]$SkipQlhost
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

# --- launcher (C#, .NET Framework 4.x compiler that ships with Windows) --------------
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
New-Item -ItemType Directory -Force (Join-Path $root 'launcher\bin') | Out-Null
Push-Location (Join-Path $root 'launcher')
& $csc /nologo /target:winexe /optimize+ /codepage:65001 /out:bin\QLLocal.exe /win32manifest:app.manifest `
    /r:System.Web.Extensions.dll /r:System.Windows.Forms.dll /r:System.Drawing.dll Backend.cs Game.cs LanDiscovery.cs MainForm.cs
Pop-Location
if ($LASTEXITCODE -ne 0) { throw 'launcher build failed' }
Write-Host 'built launcher\bin\QLLocal.exe'

# --- qlhost.dll (C, MSVC) ----------------------------------------------------------------
$qlhostDll = Join-Path $root 'qlhost\bin\qlhost.dll'
if (-not $SkipQlhost) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools not found (or use -SkipQlhost with a prebuilt qlhost\bin\qlhost.dll)' }
    $env:PATH = (Split-Path $vswhere) + ';' + $env:PATH   # vcvars64.bat calls vswhere itself
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    New-Item -ItemType Directory -Force (Join-Path $root 'qlhost\bin') | Out-Null
    Push-Location (Join-Path $root 'qlhost\bin')
    cmd /c "`"$vcvars`" >nul && cl /nologo /O2 /W3 /LD ..\qlhost.c user32.lib ole32.lib /link /OUT:qlhost.dll"
    Pop-Location
    if ($LASTEXITCODE -ne 0) { throw 'qlhost build failed' }
    Write-Host 'built qlhost\bin\qlhost.dll'
}
if (-not (Test-Path $qlhostDll)) { throw "missing $qlhostDll" }

# --- release folder ------------------------------------------------------------------------
$ue4ss = Join-Path $root 'third_party\ue4ss'
if (-not (Test-Path (Join-Path $ue4ss 'UE4SS.dll'))) { throw 'UE4SS not found: unpack UE4SS v3.0.1 into third_party\ue4ss (see third_party\README.md)' }
$out = Join-Path $root 'release\QuantumLeagueLocal'
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
function Put($src, $rel) {
    $dst = Join-Path $out $rel
    New-Item -ItemType Directory -Force (Split-Path $dst) | Out-Null
    Copy-Item $src $dst
}
Put (Join-Path $root 'launcher\bin\QLLocal.exe') 'QLLocal.exe'
Put $qlhostDll 'qlhost\qlhost.dll'
Put (Join-Path $root 'data\catalog.json') 'data\catalog.json'
Put (Join-Path $root 'data\match.ini') 'match.ini'
Put (Join-Path $root 'data\README.txt') 'README.txt'
Put (Join-Path $root 'LICENSE') 'LICENSE.txt'
# UE4SS: the DLL and its stock mods from the official release, our settings and mod list
Put (Join-Path $ue4ss 'UE4SS.dll') 'ue4ss\UE4SS.dll'
if (Test-Path (Join-Path $ue4ss 'LICENSE')) { Put (Join-Path $ue4ss 'LICENSE') 'ue4ss\LICENSE' }
Copy-Item -Recurse (Join-Path $ue4ss 'Mods') (Join-Path $out 'ue4ss\Mods')
Put (Join-Path $root 'data\UE4SS-settings.ini') 'ue4ss\UE4SS-settings.ini'
Put (Join-Path $root 'data\mods.txt') 'ue4ss\Mods\mods.txt'
# the bot mod (enabled by its enabled.txt)
Copy-Item -Recurse -Force (Join-Path $root 'mod\QLBot') (Join-Path $out 'ue4ss\Mods\QLBot')

$zip = Join-Path $root "release\QuantumLeagueLocal-$Version.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($out, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
Write-Host "release: $out"
Write-Host "zip:     $zip ($([int]((Get-Item $zip).Length / 1KB)) KB)"
