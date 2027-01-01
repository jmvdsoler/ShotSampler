# Configura, compila (VST3 + Standalone + tests), ejecuta los tests y actualiza dist\.
# Si falta external\JUCE, descarga JUCE 8.0.15 automaticamente.
param([string]$Generator = "")

$ErrorActionPreference = "Stop"

$root  = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $root "build"
$dist  = Join-Path $root "dist"

# ---------- Dependencia: JUCE 8.0.15 (no se incluye en el repositorio) ----------
$juce = Join-Path $root "external\JUCE"
if (-not (Test-Path (Join-Path $juce "CMakeLists.txt")))
{
    Write-Host "JUCE 8.0.15 no encontrado en external\JUCE; descargando (~40 MB)..."
    $ext = Join-Path $root "external"
    New-Item -ItemType Directory -Force -Path $ext | Out-Null
    $zip = Join-Path ([IO.Path]::GetTempPath()) ("JUCE-8.0.15-" + [Guid]::NewGuid().ToString("N") + ".zip")
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("juce_extract_" + [Guid]::NewGuid().ToString("N"))
    Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/juce-framework/JUCE/archive/refs/tags/8.0.15.zip" -OutFile $zip
    Expand-Archive -Path $zip -DestinationPath $tmp -Force
    Move-Item (Join-Path $tmp "JUCE-8.0.15") $juce
    Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item $zip -Force -ErrorAction SilentlyContinue
    Write-Host "JUCE 8.0.15 descargado en $juce"
}

# ---------- CMake y generador de Visual Studio ----------
$vsRoot = Join-Path $env:ProgramFiles "Microsoft Visual Studio"
$cmakePattern = "*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

$vs18 = Get-ChildItem (Join-Path $vsRoot "18\$cmakePattern") -ErrorAction SilentlyContinue | Select-Object -First 1
$vs17 = Get-ChildItem (Join-Path $vsRoot "17\$cmakePattern") -ErrorAction SilentlyContinue | Select-Object -First 1

if ($vs18)      { $cmake = $vs18.FullName }
elseif ($vs17)  { $cmake = $vs17.FullName }
else            { $cmake = "cmake" }

if (-not $Generator)
{
    if (Test-Path (Join-Path $vsRoot "18"))      { $Generator = "Visual Studio 18 2026" }
    elseif (Test-Path (Join-Path $vsRoot "17"))  { $Generator = "Visual Studio 17 2022" }
    else                                          { $Generator = "Visual Studio 17 2022" }
}

& $cmake -S $root -B $build -G $Generator -A x64
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

& $cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

& (Join-Path $build "ShotSamplerTests_artefacts\Release\ShotSamplerTests.exe")
if ($LASTEXITCODE -ne 0) { throw "Tests failed" }

New-Item -ItemType Directory -Force -Path $dist | Out-Null

$vst3Src = Join-Path $build "ShotSampler_artefacts\Release\VST3\ShotSampler.vst3"
$vst3Dst = Join-Path $dist "ShotSampler.vst3"
if (Test-Path $vst3Dst) { Remove-Item $vst3Dst -Recurse -Force }
Copy-Item $vst3Src $vst3Dst -Recurse -Force

Copy-Item (Join-Path $build "ShotSampler_artefacts\Release\Standalone\ShotSampler.exe") (Join-Path $dist "ShotSampler Standalone.exe") -Force

Write-Host ""
Write-Host "Listo: $vst3Dst"
Write-Host "Para instalar en FL Studio: cierra FL Studio y ejecuta dist\Instalar en FL Studio.cmd (admin)."
