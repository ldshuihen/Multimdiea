# Stage a clean portable distribution in dist/portable and dist/MultimediaWorkbench-Portable-win64.zip
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root "build"
$distRoot = Join-Path $root "dist"
$stageDir = Join-Path $distRoot "portable"
$cmakeText = Get-Content (Join-Path $root "CMakeLists.txt") -Raw
$version = "3.4.0"
if ($cmakeText -match 'project\(MultimediaWorkbench\s+VERSION\s+(\d+\.\d+\.\d+)') {
    $version = $Matches[1]
}
$zipPath = Join-Path $distRoot "MultimediaWorkbench-Portable-$version-win64.zip"

if (-not (Test-Path (Join-Path $buildDir "MultimediaWorkbench.exe"))) {
    throw "MultimediaWorkbench.exe not found in $buildDir. Build Release first."
}

if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null

# Copy core executable, runtime DLLs, ffmpeg sidecar, and Qt plugin directories
Copy-Item (Join-Path $buildDir "MultimediaWorkbench.exe") $stageDir
Copy-Item (Join-Path $buildDir "ffmpeg.exe") $stageDir
Copy-Item (Join-Path $buildDir "*.dll") $stageDir

foreach ($pluginDir in @("generic", "imageformats", "networkinformation", "platforms", "styles", "tls")) {
    $src = Join-Path $buildDir $pluginDir
    if (Test-Path $src) {
        Copy-Item $src (Join-Path $stageDir $pluginDir) -Recurse -Force
    }
}

# Remove QtTest.dll if present in build dir (only needed for tests)
Remove-Item (Join-Path $stageDir "Qt6Test.dll") -Force -ErrorAction SilentlyContinue

if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal

Write-Output "Portable package created:"
Write-Output "  Folder : $stageDir"
Write-Output "  Archive: $zipPath"
