<#
Сборка релиза движка одной командой из любого PowerShell (5.1 или 7).

Сама находит Visual Studio 2022, запускает его окружение (cl.exe, ninja, cmake),
конфигурирует пресет x64-relwithdebinfo с buildId/SHA и собирает GameEngine.
Упаковку делайте следующим шагом: .\scripts\package_release.ps1

Использование:
  .\scripts\build_release.ps1                       # buildId = local-<дата-время>
  .\scripts\build_release.ps1 -BuildId demo-1       # свой идентификатор сборки
#>
param(
    [string]$BuildId = "local-" + (Get-Date -Format yyyyMMdd-HHmmss),
    [string]$Sha = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$preset = "x64-relwithdebinfo"
$buildDir = Join-Path $root "out\build\$preset"

if (-not $Sha)
{
    $Sha = (& git -C $root rev-parse HEAD).Trim()
    if (-not $Sha) { throw "Не удалось получить SHA: git rev-parse HEAD" }
}

# Ищем именно VS 2022: на машине может стоять и более новый Visual Studio,
# а сборочный кэш и тулчейн настроены под 2022 (иначе ошибка STL1001).
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere не найден: $vswhere" }
$candidates = & $vswhere -all -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vs = $candidates | Where-Object { $_ -match '\\2022\\' } | Select-Object -First 1
if (-not $vs) { throw "Visual Studio 2022 с компонентом C++ x64 не найден" }

$devCmd = Join-Path $vs "Common7\Tools\VsDevCmd.bat"
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $devCmd)) { throw "Не найден $devCmd" }
if (-not (Test-Path $cmake)) { throw "Не найден $cmake" }

Write-Host "Сборка: VS = $vs" -ForegroundColor Cyan
Write-Host "buildId=$BuildId  sha=$Sha" -ForegroundColor Cyan

# Окружение VsDevCmd живёт внутри cmd-сессии, поэтому вся сборка — один вызов cmd.
$cmd = 'call "' + $devCmd + '" -arch=x64 -host_arch=x64 >nul 2>&1 && "' + $cmake + `
    '" --preset ' + $preset + ' "-DENGINE_BUILD_ID=' + $BuildId + '" "-DENGINE_COMMIT_SHA=' + $Sha + `
    '" && "' + $cmake + '" --build "' + $buildDir + '" --target GameEngine --parallel 4'
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "Сборка упала (код $LASTEXITCODE)" }

Write-Host "Сборка завершена: $buildDir" -ForegroundColor Green
Write-Host "Дальше: .\scripts\package_release.ps1" -ForegroundColor Green
