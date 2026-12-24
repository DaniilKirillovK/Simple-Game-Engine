<#
Интеграционный тест сбора краш-репорта релизного пакета.

Распаковывает GameEngine-win64.zip во временную папку вне репозитория, запускает
GameEngine.exe --crash-test <kind> отдельным процессом и проверяет:
  1. процесс аварийно завершился с ожидаемым кодом исключения;
  2. появился свежий отчёт CrashReports\<reportId> с crash.dmp, engine.log и report.txt;
  3. дамп — настоящий minidump (сигнатура MDMP, ненулевой размер);
  4. report.txt содержит reportId, buildId, sha, код исключения и поток;
  5. buildId отчёта совпадает с build.txt пакета;
  6. engine.log отчёта хранит контекст сбоя (загрузка сцены и строка "Crash test:").

Демо провала проверки: добавьте -DisableDump — движок не сохраняет дамп
(ENGINE_NO_DUMP=1), отчёт появляется, но без crash.dmp — тест завершается с кодом 1.

Использование:
  .\scripts\crash_report_test.ps1                    # ZIP из out\build\x64-relwithdebinfo\packages
  .\scripts\crash_report_test.ps1 -ZipPath <ZIP>     # проверить конкретный архив
  .\scripts\crash_report_test.ps1 -CrashKind access  # другой сбой из меню Crash test
  .\scripts\crash_report_test.ps1 -DisableDump       # ожидаемый ПРОВАЛ (демо)
  .\scripts\crash_report_test.ps1 -KeepTemp          # не удалять распакованную папку
#>
param(
    [string]$ZipPath = "$PSScriptRoot/../out/build/x64-relwithdebinfo/packages/GameEngine-win64.zip",
    [ValidateSet("divide", "access", "assert")]
    [string]$CrashKind = "divide",
    [switch]$DisableDump,
    [int]$ExitTimeoutSeconds = 90,
    [switch]$KeepTemp
)

$ErrorActionPreference = "Stop"

$expectedException = @{
    divide = [Convert]::ToUInt64("0xC0000094", 16)  # STATUS_INTEGER_DIVIDE_BY_ZERO
    access = [Convert]::ToUInt64("0xC0000005", 16)  # STATUS_ACCESS_VIOLATION
    assert = [Convert]::ToUInt64("0xC0000420", 16)  # STATUS_ASSERTION_FAILURE
}[$CrashKind]
$crashLogLine = @{
    divide = "Crash test: Integer divide by zero"
    access = "Crash test: Access violation"
    assert = "Crash test: Assertion failure"
}[$CrashKind]

$clearedVariables = @(
    "ENGINE_SCENE", "ENGINE_CONSOLE_CMD", "ENGINE_DISABLE_INSTANCING",
    "ENGINE_DISABLE_INDIRECT", "ENGINE_VERIFY_SINGLE_PASS", "ENGINE_NO_DUMP"
)

$exitCode = 1
$tempDir = $null
$packageDir = $null
$proc = $null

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
    catch { return "" }
    finally { if ($stream) { $stream.Dispose() } }
}

try
{
    if (-not (Test-Path -LiteralPath $ZipPath -PathType Leaf))
    {
        throw "Архив не найден: $ZipPath (сначала выполните scripts/package_release.ps1)"
    }
    $zip = (Resolve-Path -LiteralPath $ZipPath).Path

    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\', '/')
    $repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..")).TrimEnd('\', '/')
    if ($tempRoot.Equals($repoRoot, [StringComparison]::OrdinalIgnoreCase) -or
        $tempRoot.StartsWith("$repoRoot\", [StringComparison]::OrdinalIgnoreCase))
    {
        throw "Временная папка должна быть вне репозитория: $tempRoot"
    }

    $tempDir = Join-Path $tempRoot ("GameEngine-crash-" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
    $packageDir = Join-Path $tempDir "package"
    New-Item -ItemType Directory -Path $packageDir -Force | Out-Null
    Expand-Archive -LiteralPath $zip -DestinationPath $packageDir -Force
    Write-Host "Пакет распакован во временную папку вне репозитория: $packageDir"

    foreach ($file in "GameEngine.exe", "build.txt", "assets\scenes\ai_evacuation.json")
    {
        if (-not (Test-Path -LiteralPath (Join-Path $packageDir $file) -PathType Leaf))
        {
            throw "В пакете не хватает файла: $file"
        }
    }
    $metadata = Get-Content -LiteralPath (Join-Path $packageDir "build.txt") -Raw | ConvertFrom-StringData
    if (-not $metadata.buildId -or -not $metadata.sha)
    {
        throw "Некорректный build.txt в пакете"
    }
    Write-Host "Пакет: buildId=$($metadata.buildId) sha=$($metadata.sha)"

    $crashRoot = Join-Path $packageDir "CrashReports"
    $reportsBefore = @()
    if (Test-Path -LiteralPath $crashRoot)
    {
        $reportsBefore = @(Get-ChildItem -LiteralPath $crashRoot -Directory |
            ForEach-Object { $_.FullName })
    }

    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = Join-Path $packageDir "GameEngine.exe"
    $startInfo.WorkingDirectory = $packageDir
    $startInfo.UseShellExecute = $false
    $startInfo.Arguments = "--crash-test $CrashKind"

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
    if ($DisableDump)
    {
        if ($PSVersionTable.PSEdition -eq "Core") { $startInfo.Environment["ENGINE_NO_DUMP"] = "1" }
        else { $startInfo.EnvironmentVariables["ENGINE_NO_DUMP"] = "1" }
        Write-Host "Демо провала: сохранение дампа отключено (ENGINE_NO_DUMP=1)"
    }

    $proc = [Diagnostics.Process]::Start($startInfo)
    if (-not $proc) { throw "Не удалось запустить GameEngine.exe" }
    try { $null = $proc.Handle } catch { }

    if (-not $proc.WaitForExit($ExitTimeoutSeconds * 1000))
    {
        $proc.Kill()
        $proc.WaitForExit()
        throw "Движок не завершился за $ExitTimeoutSeconds с"
    }
    # ExitCode .NET отрицательный (NTSTATUS); маска с суффиксом L не зависит от
    # того, как редакция PowerShell трактует hex-литералы.
    $procExit = [int64]$proc.ExitCode -band 0xFFFFFFFFL
    Write-Host ("Процесс завершился: код 0x{0:X8} ({1})" -f $procExit, $proc.ExitCode)
    if ($procExit -ne $expectedException)
    {
        throw ("Ожидался код исключения 0x{0:X8} для '{1}', получен 0x{2:X8}" -f `
            $expectedException, $CrashKind, $procExit)
    }

    # Новый отчёт — каталог CrashReports\<id>, которого не было до запуска.
    $reportDirs = @()
    if (Test-Path -LiteralPath $crashRoot)
    {
        $reportDirs = @(Get-ChildItem -LiteralPath $crashRoot -Directory |
            ForEach-Object { $_.FullName } |
            Where-Object { $reportsBefore -notcontains $_ })
    }
    if ($reportDirs.Count -eq 0)
    {
        throw "Свежий отчёт не появился: CrashReports\<reportId> отсутствует"
    }
    $reportDir = $reportDirs | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    Write-Host "Свежий отчёт: $reportDir"

    $reportPath = Join-Path $reportDir "report.txt"
    $dumpPath = Join-Path $reportDir "crash.dmp"
    $logPath = Join-Path $reportDir "engine.log"

    if (-not (Test-Path -LiteralPath $reportPath -PathType Leaf))
    {
        throw "В отчёте нет report.txt"
    }
    $report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-StringData
    foreach ($key in "reportId", "timeUtc", "buildId", "sha", "exception", "threadId", "dumpError", "logError")
    {
        if (-not $report.ContainsKey($key))
        {
            throw "В report.txt нет поля $key"
        }
    }
    Write-Host "report.txt: reportId=$($report.reportId) exception=$($report.exception) threadId=$($report.threadId) dumpError=$($report.dumpError) logError=$($report.logError)"

    if ($report.buildId -ne $metadata.buildId)
    {
        throw "buildId отчёта ($($report.buildId)) не совпадает с build.txt пакета ($($metadata.buildId))"
    }
    if ($report.sha -ne $metadata.sha)
    {
        throw "sha отчёта ($($report.sha)) не совпадает с build.txt пакета ($($metadata.sha))"
    }
    if ([Convert]::ToUInt64($report.exception, 16) -ne $expectedException)
    {
        throw "Код исключения в отчёте ($($report.exception)) не совпадает с ожидаемым 0x{0:X8}" -f $expectedException
    }
    if ([Convert]::ToUInt32($report.threadId) -eq 0)
    {
        throw "В отчёте нет аварийного потока (threadId=0)"
    }
    if ($report.logError -ne "0")
    {
        throw "Копия engine.log не сохранилась (logError=$($report.logError))"
    }

    if (-not (Test-Path -LiteralPath $dumpPath -PathType Leaf))
    {
        if ($DisableDump)
        {
            # Ожидаемый провал демо: отчёт есть, дампа нет.
            throw "Дампа нет (ENGINE_NO_DUMP=1): crash.dmp отсутствует — проверка честно провалена"
        }
        throw "Дампа нет: crash.dmp отсутствует (dumpError=$($report.dumpError))"
    }
    $dump = Get-Item -LiteralPath $dumpPath
    if ($dump.Length -lt 1024)
    {
        throw "Дамп слишком мал ($($dump.Length) байт) — не похож на minidump"
    }
    $stream = [IO.File]::OpenRead($dumpPath)
    try
    {
        $signature = New-Object byte[] 4
        $null = $stream.Read($signature, 0, 4)
        if ([Text.Encoding]::ASCII.GetString($signature) -ne "MDMP")
        {
            throw "Файл crash.dmp не является minidump (нет сигнатуры MDMP)"
        }
    }
    finally { $stream.Dispose() }
    if ($report.dumpError -ne "0")
    {
        throw "Дамп сохранён, но dumpError=$($report.dumpError) вместо 0"
    }
    Write-Host "Дамп корректен: $dumpPath ($($dump.Length) байт, сигнатура MDMP)"

    $log = Read-SharedText $logPath
    if (-not $log)
    {
        throw "В отчёте нет копии engine.log"
    }
    if (-not $log.Contains("Scene loaded successfully from: assets\scenes\ai_evacuation.json"))
    {
        throw "engine.log отчёта не содержит загрузку сцены"
    }
    if (-not $log.Contains($crashLogLine))
    {
        throw "engine.log отчёта не содержит строку '$crashLogLine' (контекст последнего действия)"
    }
    Write-Host "Контекст в engine.log: сцена загружена, есть '$crashLogLine'"

    if ($DisableDump)
    {
        # Недостижимо при честной проверке: дамп отключён, тест должен был упасть выше.
        throw "Внутренняя ошибка: -DisableDump должен приводить к провалу проверки"
    }

    Write-Host "Интеграционный краш-тест пройден: свежий отчёт, дамп с контекстом, buildId совпадает"
    $exitCode = 0
}
catch
{
    Write-Host "CRASH REPORT TEST FAILED: $($_.Exception.Message)" -ForegroundColor Red
    if ($packageDir -and (Test-Path -LiteralPath $packageDir))
    {
        $crashRoot = Join-Path $packageDir "CrashReports"
        if (Test-Path -LiteralPath $crashRoot)
        {
            Write-Host "--- CrashReports ---"
            Get-ChildItem -LiteralPath $crashRoot -Recurse -File -ErrorAction SilentlyContinue |
                ForEach-Object { Write-Host "  $($_.FullName)" }
        }
        $logPath = Join-Path $packageDir "engine.log"
        if (Test-Path -LiteralPath $logPath -PathType Leaf)
        {
            Write-Host "--- engine.log (последние 15 строк) ---"
            @(Read-SharedText $logPath -split "\r?\n" | Where-Object { $_ -ne "" }) |
                Select-Object -Last 15 | ForEach-Object { Write-Host "  $_" }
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
    Write-Host "CRASH REPORT TEST PASSED" -ForegroundColor Green
}
exit $exitCode
