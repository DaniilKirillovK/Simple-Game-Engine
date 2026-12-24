param(
    [string]$BuildDir = "$PSScriptRoot/../out/build/x64-relwithdebinfo"
)

$ErrorActionPreference = "Stop"
# Windows PowerShell 5.1 does not load the compression assemblies by default
# (pwsh 7 does). ZipArchive lives in System.IO.Compression, the entry helpers
# in System.IO.Compression.FileSystem.
try { Add-Type -AssemblyName System.IO.Compression -ErrorAction Stop } catch { }
try { Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop } catch { }
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$output = Join-Path $build "packages"
$metadata = Get-Content -LiteralPath "$build/build.txt" -Raw | ConvertFrom-StringData
if (!$metadata.buildId -or $metadata.sha -notmatch '^[0-9a-f]{40}$') {
    throw "Invalid build.txt. Configure ENGINE_BUILD_ID and ENGINE_COMMIT_SHA before building."
}

# List the files used by the evacuation scene explicitly. Never ship a local log or dump.
$runtime = @(
    "GameEngine.exe", "build.txt", "imgui.ini",
    "assimp-vc143-mt.dll", "dxcompiler.dll", "dxil.dll", "python3.dll", "python312.dll",
    "python/python312.zip", "python/LICENSE.txt",
    "assets/common/icon_folder.png", "assets/common/icon_model.png", "assets/common/icon_scene.png",
    "assets/scenes/ai_evacuation.json", "scripts/evacuation_agent.py",
    "Shaders/Default.vert", "Shaders/Default.frag", "Shaders/Scene.hlsli",
    "Shaders/Overlay.vert", "Shaders/Overlay.frag"
)
$runtime += Get-ChildItem "$build/python/*" -File -Include *.pyd,*.dll |
    ForEach-Object { "python/$($_.Name)" }
$symbols = @("GameEngine.pdb", "build.txt")

function New-EngineArchive([string]$Name, [string[]]$Files) {
    $path = Join-Path $output $Name
    $stream = [IO.File]::Create($path)
    # New-Object resolves the type at runtime: Windows PowerShell 5.1 resolves
    # type literals at parse time, before the Add-Type above could run.
    $zip = New-Object System.IO.Compression.ZipArchive -ArgumentList @($stream, "Create")
    try {
        foreach ($file in $Files) {
            $source = Join-Path $build $file
            if ((Get-Item -LiteralPath $source).Length -eq 0) { throw "Empty file: $source" }
            $entry = $zip.CreateEntry($file.Replace('\', '/'))
            $entryStream = $entry.Open()
            try {
                $fileStream = [IO.File]::OpenRead($source)
                try { $fileStream.CopyTo($entryStream) } finally { $fileStream.Dispose() }
            }
            finally { $entryStream.Dispose() }
        }
    }
    finally {
        $zip.Dispose()
        $stream.Dispose()
    }
}

New-Item -ItemType Directory -Path $output -Force | Out-Null
New-EngineArchive "GameEngine-win64.zip" $runtime
New-EngineArchive "GameEngine-symbols.zip" $symbols
