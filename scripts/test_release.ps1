#requires -Version 5.1
param(
    [string]$ZipPath = "$PSScriptRoot/../out/build/x64-relwithdebinfo/packages/GameEngine-win64.zip",
    [switch]$RemoveAgentScript
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = (Resolve-Path -LiteralPath $ZipPath).ProviderPath
$tempRoot = [IO.Path]::GetTempPath()
$testDir = Join-Path $tempRoot ("GameEngine-test-" + [guid]::NewGuid().ToString("N"))
$work = New-Item -ItemType Directory -Path $testDir
try {
    Write-Host "Archive: $archive"
    Write-Host "Unpacking to: $testDir"
    [IO.Compression.ZipFile]::ExtractToDirectory($archive, $testDir)
    if ($RemoveAgentScript) {
        Write-Host "Demo: removing scripts/evacuation_agent.py from the temporary copy"
        Remove-Item -LiteralPath (Join-Path $testDir "scripts/evacuation_agent.py")
    }

    # Windows resolves these before the engine can report a missing file itself.
    foreach ($file in "GameEngine.exe", "python312.dll", "assimp-vc143-mt.dll", "dxcompiler.dll") {
        if (!(Test-Path -LiteralPath (Join-Path $testDir $file) -PathType Leaf)) {
            throw "Release test FAILED: missing resource: $file"
        }
    }

    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $testDir "GameEngine.exe"
    $start.WorkingDirectory = $testDir
    $start.UseShellExecute = $false
    $start.Arguments = "--release-test"
    $process = [Diagnostics.Process]::Start($start)
    try {
        if (!$process.WaitForExit(60000)) {
            $process.Kill()
            $process.WaitForExit()
            throw "Release test timed out after 60 seconds"
        }
        if ($process.ExitCode -ne 0) {
            [Console]::Error.WriteLine("GameEngine exit code $($process.ExitCode)")
            exit 1
        }
    }
    finally {
        $process.Dispose()
    }

    $log = Join-Path $testDir "engine.log"
    if (!(Select-String -LiteralPath $log -SimpleMatch "Release test PASSED: north field 50/50" -Quiet)) {
        throw "The engine did not confirm the evacuation in engine.log"
    }
}
finally {
    if ($work.FullName -eq [IO.Path]::GetFullPath($testDir)) {
        Remove-Item -LiteralPath $work.FullName -Recurse -Force
    }
}
