# Build a self-contained Hornet for Windows (x64) and zip it in dist/.
#
#   pwsh tools/package_windows.ps1
#
# Needs, in the environment: Qt 6 for MSVC (qmake and windeployqt on PATH,
# with the Qt Image Formats and Qt Multimedia modules), the MSVC build tools
# (a "Developer PowerShell"), and optionally SDL2_DIR pointing at the SDL2
# development package for Visual C++ for gamepad support.
#
# 1. qmake + nmake (release) in build-windows/
# 2. copy Hornet.exe to dist/Hornet/ and run windeployqt (Qt DLLs, platform,
#    WebP and multimedia plugins); add SDL2.dll
# 3. launch test: the packaged app must start and keep running
# 4. dist/Hornet-<version>-windows-x64.zip
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$root = (Get-Location).Path
$version = (Select-String -Path Hornet.pro -Pattern '^VERSION\s*=\s*(\S+)').Matches[0].Groups[1].Value

New-Item -ItemType Directory -Force build-windows | Out-Null
Push-Location build-windows
qmake ..\Hornet.pro CONFIG+=release
if ($LASTEXITCODE) { throw 'qmake failed' }
$make = if (Get-Command jom -ErrorAction SilentlyContinue) { 'jom' } else { 'nmake' }
& $make
if ($LASTEXITCODE) { throw "$make failed" }
Pop-Location

$exe = Get-ChildItem build-windows -Recurse -Filter Hornet.exe | Select-Object -First 1
if (-not $exe) { throw 'Hornet.exe was not built' }

$dist = Join-Path $root 'dist'
$app = Join-Path $dist 'Hornet'
if (Test-Path $app) { Remove-Item $app -Recurse -Force }
New-Item -ItemType Directory -Force $app | Out-Null
Copy-Item $exe.FullName $app
windeployqt --release --no-translations --no-system-d3d-compiler --no-opengl-sw (Join-Path $app 'Hornet.exe')
if ($LASTEXITCODE) { throw 'windeployqt failed' }
if ($env:SDL2_DIR) {
    Copy-Item (Join-Path $env:SDL2_DIR 'lib\x64\SDL2.dll') $app
}
if (-not (Test-Path (Join-Path $app 'imageformats\qwebp.dll'))) {
    throw 'the WebP image plugin was not deployed (install the Qt Image Formats module)'
}

# Launch test, headless: Qt's offscreen platform from the Qt install.
$qtPlugins = (& qmake -query QT_INSTALL_PLUGINS).Trim()
$env:QT_QPA_PLATFORM = 'offscreen'
$env:QT_QPA_PLATFORM_PLUGIN_PATH = Join-Path $qtPlugins 'platforms'
$p = Start-Process -FilePath (Join-Path $app 'Hornet.exe') -PassThru
Start-Sleep -Seconds 8
$alive = -not $p.HasExited
if ($alive) { Stop-Process -Id $p.Id -Force }
Remove-Item Env:QT_QPA_PLATFORM, Env:QT_QPA_PLATFORM_PLUGIN_PATH
if (-not $alive) { throw "packaged app exited during startup (code $($p.ExitCode))" }
Write-Host 'launch test passed'

$zip = Join-Path $dist "Hornet-$version-windows-x64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $app -DestinationPath $zip
Write-Host "built $zip"
