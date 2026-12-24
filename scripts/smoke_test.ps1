<#
Smoke-тест релизного пакета.

Запускает движок из GameEngine-win64.zip, распакованного во временную папку вне
репозитория, подтверждает загрузку сцены и проверяет штатный выход без
краш-репорта. При ошибке печатает причину и последние строки engine.log и
завершается с ненулевым кодом.

Использование:
  .\scripts\smoke_test.ps1                  # ZIP из out\build\x64-relwithdebinfo\packages
  .\scripts\smoke_test.ps1 -ZipPath <ZIP>   # проверить конкретный архив
  .\scripts\smoke_test.ps1 -KeepTemp        # не удалять распакованную папку после успеха
#>
param(
    [string]$ZipPath = "$PSScriptRoot/../out/build/x64-relwithdebinfo/packages/GameEngine-win64.zip",
    [int]$StartupTimeoutSeconds = 180,
    [int]$ExitTimeoutSeconds = 90,
    [int]$SettleSeconds = 2,
    [switch]$KeepTemp
)

$ErrorActionPreference = "Stop"

$scenePath = "assets\scenes\ai_evacuation.json"
$sceneLoadedLine = "Scene loaded successfully from: $scenePath"
$mainLoopLine = "Entering main loop"
$finishedLine = "Main loop finished"
$terminatedLine = "Engine terminated"

# Обязательный состав пакета: те же файлы, что перечисляет scripts/package_release.ps1.
$requiredFiles = @(
    "GameEngine.exe", "build.txt", "imgui.ini",
    "assimp-vc143-mt.dll", "dxcompiler.dll", "dxil.dll", "python3.dll", "python312.dll",
    "python/python312.zip", $scenePath, "scripts/evacuation_agent.py",
    "Shaders/Default.vert", "Shaders/Default.frag", "Shaders/Scene.hlsli",
    "Shaders/Overlay.vert", "Shaders/Overlay.frag"
)

# Переменные окружения, которые меняют поведение движка и не должны влиять на прогон.
$clearedVariables = @(
    "ENGINE_SCENE", "ENGINE_CONSOLE_CMD", "ENGINE_DISABLE_INSTANCING",
    "ENGINE_DISABLE_INDIRECT", "ENGINE_VERIFY_SINGLE_PASS"
)

# Строки, которыми движок сообщает, что сцена не загрузилась: ждать таймаут не нужно.
$sceneFailureMarkers = @(
    "setupTestScene: scene file not found",
    "Failed to load scene",
    "Failed to open file for reading"
)

# engine.log открыт процессом движка, поэтому читаем его с общим доступом.
function Read-SharedText([string]$Path)
{
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return "" }

    $stream = $null
    try
    {
        $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
            ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
        $reader = [IO.StreamReader]::new($stream)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    }
    catch
    {
        return ""
    }
    finally
    {
        if ($stream) { $stream.Dispose() }
    }
}

function Show-EngineLog([string]$Path, [int]$MaxLines = 200)
{
    $text = Read-SharedText $Path
    if (-not $text)
    {
        Write-Host "--- engine.log не найден: $Path ---"
        return
    }

    $lines = @($text -split "\r?\n" | Where-Object { $_ -ne "" })
    Write-Host "--- engine.log ($($lines.Count) строк) ---"
    $lines | Select-Object -Last $MaxLines | ForEach-Object { Write-Host "  $_" }
}

function Get-LineContaining([string]$Text, [string]$Needle)
{
    foreach ($line in ($Text -split "\r?\n"))
    {
        if ($line.Contains($Needle)) { return $line.Trim() }
    }
    return ""
}

$exitCode = 1
$tempDir = $null
$packageDir = $null
$proc = $null
$failedLogCopy = $null

try
{
    if (-not (Test-Path -LiteralPath $ZipPath -PathType Leaf))
    {
        throw "Архив не найден: $ZipPath (сначала выполните scripts/package_release.ps1)"
    }
    $zip = (Resolve-Path -LiteralPath $ZipPath).Path
    $failedLogCopy = Join-Path (Split-Path -Parent $zip) "smoke-failed-engine.log"
    Remove-Item -LiteralPath $failedLogCopy -Force -ErrorAction SilentlyContinue

    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\', '/')
    $repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..")).TrimEnd('\', '/')
    if ($tempRoot.Equals($repoRoot, [StringComparison]::OrdinalIgnoreCase) -or
        $tempRoot.StartsWith("$repoRoot\", [StringComparison]::OrdinalIgnoreCase))
    {
        throw "Временная папка должна быть вне репозитория: $tempRoot"
    }

    $tempDir = Join-Path $tempRoot ("GameEngine-smoke-" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
    $packageDir = Join-Path $tempDir "package"
    New-Item -ItemType Directory -Path $packageDir -Force | Out-Null

    try { Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop } catch { }
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $packageDir)
    Write-Host "Пакет распакован во временную папку вне репозитория: $packageDir"

    $missing = @($requiredFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $packageDir $_) -PathType Leaf) })
    if ($missing.Count -gt 0)
    {
        throw ("В пакете не хватает файлов: " + ($missing -join ", "))
    }
    $pythonModules = @(Get-ChildItem -LiteralPath (Join-Path $packageDir "python") -Filter "*.pyd" -File -ErrorAction SilentlyContinue)
    if ($pythonModules.Count -eq 0)
    {
        throw "В пакете нет модулей python/*.pyd"
    }

    $metadata = Get-Content -LiteralPath (Join-Path $packageDir "build.txt") -Raw | ConvertFrom-StringData
    if (-not $metadata.buildId -or -not $metadata.sha)
    {
        throw "Некорректный build.txt в пакете"
    }
    Write-Host "Пакет: buildId=$($metadata.buildId) sha=$($metadata.sha)"

    $logPath = Join-Path $packageDir "engine.log"
    $crashDir = Join-Path $packageDir "CrashReports"

    # Явный ProcessStartInfo: рабочий каталог движка должен совпадать с распакованным пакетом.
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = Join-Path $packageDir "GameEngine.exe"
    $startInfo.WorkingDirectory = $packageDir
    $startInfo.UseShellExecute = $false

    # Переменные ENGINE_* убираем только из окружения дочернего процесса, не трогая окружение
    # раннера: движок считает любую определённую переменную включённой опцией, даже пустую.
    # В pwsh 7 (Core) это $startInfo.Environment, в Windows PowerShell 5.1 — EnvironmentVariables.
    if ($PSVersionTable.PSEdition -eq "Core")
    {
        foreach ($key in @($startInfo.Environment.Keys))
        {
            if ($clearedVariables -contains $key) { [void]$startInfo.Environment.Remove($key) }
        }
    }
    else
    {
        foreach ($key in @($startInfo.EnvironmentVariables.Keys))
        {
            if ($clearedVariables -contains $key) { $startInfo.EnvironmentVariables.Remove($key) }
        }
    }

    $proc = [Diagnostics.Process]::Start($startInfo)
    if (-not $proc) { throw "Не удалось запустить GameEngine.exe" }

    # Хэндл нужен, чтобы после выхода процесса прочитать его код возврата.
    try { $null = $proc.Handle } catch { }

    # engine.log создаётся первым же действием main(), поэтому его отсутствие означает запуск не из пакета.
    $logDeadline = (Get-Date).AddSeconds(30)
    while (-not (Test-Path -LiteralPath $logPath -PathType Leaf))
    {
        if ($proc.HasExited)
        {
            throw ("Движок завершился до создания engine.log, код 0x{0:X8}" -f $proc.ExitCode)
        }
        if ((Get-Date) -ge $logDeadline)
        {
            throw "Журнал engine.log не появился в распакованной папке: движок запущен не из пакета (ожидался $logPath)"
        }
        Start-Sleep -Milliseconds 200
    }
    Write-Host "Журнал запуска: $logPath"

    $deadline = (Get-Date).AddSeconds($StartupTimeoutSeconds)
    while ($true)
    {
        if ($proc.HasExited)
        {
            throw ("Движок завершился до загрузки сцены, код 0x{0:X8}" -f $proc.ExitCode)
        }
        if (Test-Path -LiteralPath $crashDir)
        {
            throw "Во время запуска появился CrashReports"
        }
        $log = Read-SharedText $logPath
        foreach ($marker in $sceneFailureMarkers)
        {
            if ($log.Contains($marker))
            {
                throw ("Движок не загрузил сцену: " + (Get-LineContaining $log $marker))
            }
        }
        $sceneSeen = $log.Contains($sceneLoadedLine)
        $loopSeen = $log.Contains($mainLoopLine)
        if ($sceneSeen -and $loopSeen) { break }
        if ((Get-Date) -ge $deadline)
        {
            $missingMarkers = @()
            if (-not $sceneSeen) { $missingMarkers += "'$sceneLoadedLine'" }
            if (-not $loopSeen) { $missingMarkers += "'$mainLoopLine'" }
            throw ("Движок не загрузил сцену за $StartupTimeoutSeconds с: в engine.log нет " + ($missingMarkers -join " и "))
        }
        Start-Sleep -Milliseconds 500
    }
    Write-Host "Сцена загружена: $sceneLoadedLine"

    # Даём движку отрисовать несколько кадров, чтобы сбой проявился до закрытия окна.
    Start-Sleep -Seconds $SettleSeconds
    if ($proc.HasExited)
    {
        throw ("Движок завершился сам до закрытия окна, код 0x{0:X8}" -f $proc.ExitCode)
    }
    if (Test-Path -LiteralPath $crashDir)
    {
        throw "После загрузки сцены появился CrashReports"
    }

    $proc.Refresh()
    if (-not $proc.CloseMainWindow())
    {
        throw "Не удалось отправить WM_CLOSE окну движка (CloseMainWindow вернул false)"
    }
    if (-not $proc.WaitForExit($ExitTimeoutSeconds * 1000))
    {
        throw "Движок не завершился за $ExitTimeoutSeconds с после закрытия окна"
    }
    if ($proc.ExitCode -ne 0)
    {
        throw ("Движок завершился с кодом 0x{0:X8} вместо 0" -f $proc.ExitCode)
    }

    $log = Read-SharedText $logPath
    if (-not $log) { throw "Файл engine.log не найден в распакованном пакете" }
    foreach ($line in @($finishedLine, $terminatedLine))
    {
        if (-not $log.Contains($line))
        {
            throw "В engine.log нет строки '$line': выход не штатный"
        }
    }
    if ($log.Contains("Crash test:"))
    {
        throw "В engine.log есть отметка тестового сбоя"
    }
    $buildMarker = "buildId=$($metadata.buildId) sha=$($metadata.sha)"
    if (-not $log.Contains($buildMarker))
    {
        throw "buildId и sha в engine.log не совпадают с build.txt пакета ($buildMarker)"
    }
    if (Test-Path -LiteralPath $crashDir)
    {
        throw "После штатного выхода появился CrashReports"
    }
    $reportFiles = @(Get-ChildItem -LiteralPath $packageDir -Recurse -Filter "report.txt" -File -ErrorAction SilentlyContinue)
    if ($reportFiles.Count -gt 0)
    {
        throw ("Найден файл краш-репорта: " + $reportFiles[0].FullName)
    }

    $adapter = [regex]::Match($log, "(Direct3D 12: [^\r\n]+|Vulkan: [^\r\n]+)").Value
    if ($adapter) { Write-Host "Графический адаптер: $adapter" }
    Write-Host "Движок штатно завершился: код 0, в журнале есть '$finishedLine' и '$terminatedLine'"
    Write-Host "Краш-репорт не появился: $crashDir отсутствует"
    $exitCode = 0
}
catch
{
    Write-Host "SMOKE TEST FAILED: $($_.Exception.Message)" -ForegroundColor Red
    if ($packageDir -and (Test-Path -LiteralPath $packageDir))
    {
        $logPath = Join-Path $packageDir "engine.log"
        Show-EngineLog $logPath
        if ($failedLogCopy -and (Test-Path -LiteralPath $logPath -PathType Leaf))
        {
            try
            {
                Copy-Item -LiteralPath $logPath -Destination $failedLogCopy -Force
                Write-Host "Копия журнала для разбора: $failedLogCopy"
            }
            catch { }
        }
        $crashDir = Join-Path $packageDir "CrashReports"
        if (Test-Path -LiteralPath $crashDir)
        {
            Write-Host "--- CrashReports ---"
            Get-ChildItem -LiteralPath $crashDir -Recurse -File -ErrorAction SilentlyContinue |
                ForEach-Object { Write-Host "  $($_.FullName)" }
        }
    }
}
finally
{
    if ($proc)
    {
        try
        {
            if (-not $proc.HasExited)
            {
                $proc.Kill()
                $proc.WaitForExit(10000) | Out-Null
            }
        }
        catch { }
        try { $proc.Dispose() } catch { }
    }

    if ($tempDir -and (Test-Path -LiteralPath $tempDir))
    {
        if ($exitCode -eq 0 -and -not $KeepTemp)
        {
            Remove-Item -LiteralPath $tempDir -Recurse -Force -ErrorAction SilentlyContinue
            if (Test-Path -LiteralPath $tempDir)
            {
                Write-Host "Не удалось удалить временную папку: $tempDir"
            }
        }
        else
        {
            Write-Host "Распакованная папка сохранена для разбора: $packageDir"
        }
    }
}

if ($exitCode -eq 0)
{
    Write-Host "SMOKE TEST PASSED" -ForegroundColor Green
}
exit $exitCode
