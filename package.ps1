$ErrorActionPreference = 'Stop'

$ProjectDir = $PSScriptRoot
$ReleaseDir = Join-Path -Path $ProjectDir -ChildPath "ReleasePackage"
$ZipFile = Join-Path -Path $ProjectDir -ChildPath "LiveWallpaper_Release.zip"
$BuildOutputDir = Join-Path $ProjectDir "build"
if (!(Test-Path (Join-Path $BuildOutputDir "LiveWallpaper.exe")) -and
    (Test-Path (Join-Path $BuildOutputDir "Release\LiveWallpaper.exe"))) {
    $BuildOutputDir = Join-Path $BuildOutputDir "Release"
}
$ApplicationExe = Join-Path $BuildOutputDir "LiveWallpaper.exe"
$ShaderDll = Join-Path $BuildOutputDir "live_wallpaper_rust.dll"
if (!(Test-Path $ApplicationExe -PathType Leaf) -or !(Test-Path $ShaderDll -PathType Leaf)) {
    throw "Build outputs are missing from '$BuildOutputDir'. Build LiveWallpaper before packaging."
}

Write-Host "Creating Release folder..."
if (Test-Path $ReleaseDir) {
    Remove-Item -Path $ReleaseDir -Recurse -Force
}
New-Item -Path $ReleaseDir -ItemType Directory | Out-Null

Write-Host "Copying executable and DLLs..."
Copy-Item -Path $ApplicationExe -Destination $ReleaseDir
Copy-Item -Path $ShaderDll -Destination $ReleaseDir

# Bundle D3DCompiler_47.dll — required for runtime shader compilation.
# This DLL may NOT exist on fresh/clean Windows installs, causing silent render failure.
$d3dCompilerPath = "C:\Windows\System32\D3DCompiler_47.dll"
if (Test-Path $d3dCompilerPath) {
    Copy-Item -Path $d3dCompilerPath -Destination $ReleaseDir
    Write-Host "Bundled D3DCompiler_47.dll from System32."
} else {
    Write-Host "WARNING: D3DCompiler_47.dll not found in System32! Shader compilation will fail on target." -ForegroundColor Yellow
}

Write-Host "Copying sample shaders..."
$ShaderSourceDir = Join-Path $ProjectDir "shaders"
if (Test-Path $ShaderSourceDir) {
    $ShaderPackageDir = Join-Path $ReleaseDir "shaders"
    New-Item -Path $ShaderPackageDir -ItemType Directory -Force | Out-Null
    Copy-Item -Path (Join-Path $ShaderSourceDir "*") -Destination $ShaderPackageDir -Recurse
}

Write-Host "Copying README..."
if (Test-Path (Join-Path $ProjectDir "README.md")) {
    Copy-Item -Path (Join-Path $ProjectDir "README.md") -Destination $ReleaseDir
}

Write-Host "Zipping the package..."
if (Test-Path $ZipFile) {
    Remove-Item -Path $ZipFile -Force
}
Compress-Archive -Path "$ReleaseDir\*" -DestinationPath $ZipFile

Write-Host "Cleaning up Release folder..."
Remove-Item -Path $ReleaseDir -Recurse -Force

Write-Host "Packaging complete! Distribute the following file:"
Write-Host $ZipFile
