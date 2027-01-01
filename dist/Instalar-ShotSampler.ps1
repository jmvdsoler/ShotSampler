# Instala o actualiza ShotSampler.vst3 en C:\Program Files\Common Files\VST3.
# Pide permisos de administrador automaticamente (UAC).
# Cierra FL Studio antes de ejecutarlo: mientras FL64.exe esta abierto, Windows bloquea el plugin.
#
# Uso:
#   Instalar en FL Studio.cmd                      -> instalar / actualizar
#   powershell -ExecutionPolicy Bypass -File Instalar-ShotSampler.ps1 -Uninstall   -> desinstalar
param([switch]$Uninstall)

$ErrorActionPreference = "Stop"

$src = Join-Path $PSScriptRoot "ShotSampler.vst3"
$vstRoot = Join-Path $env:CommonProgramFiles "VST3"
$dst = Join-Path $vstRoot "ShotSampler.vst3"
$marker = Join-Path $dst "Contents\x86_64-win\ShotSampler.vst3"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin)
{
    $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    if ($Uninstall) { $argList += "-Uninstall" }
    try
    {
        Start-Process powershell.exe -Verb RunAs -ArgumentList $argList -Wait
    }
    catch
    {
        Write-Host "Instalacion cancelada (no se concedieron permisos de administrador)." -ForegroundColor Yellow
        Read-Host "Pulsa Enter para salir"
        exit 1
    }
    exit $LASTEXITCODE
}

$fl = Get-Process FL64, FL32, "FL64 (scaled)", "FL32 (scaled)" -ErrorAction SilentlyContinue
if ($fl)
{
    Write-Host "FL Studio esta abierto. Cierralo completamente y vuelve a ejecutar el instalador." -ForegroundColor Yellow
    Read-Host "Pulsa Enter para salir"
    exit 1
}

try
{
    if ($Uninstall)
    {
        if (Test-Path -LiteralPath $dst)
        {
            Remove-Item -LiteralPath $dst -Recurse -Force
            Write-Host "ShotSampler desinstalado de: $dst" -ForegroundColor Green
        }
        else
        {
            Write-Host "ShotSampler no estaba instalado en: $dst" -ForegroundColor Yellow
        }
        Read-Host "Pulsa Enter para salir"
        exit 0
    }

    if (-not (Test-Path -LiteralPath $src))
    {
        Write-Host "No se encuentra $src" -ForegroundColor Red
        Write-Host "Descomprime el ZIP completo (ShotSampler.vst3 debe estar junto a este script)." -ForegroundColor Red
        Read-Host "Pulsa Enter para salir"
        exit 1
    }

    New-Item -ItemType Directory -Force -Path $vstRoot | Out-Null
    if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force }
    Copy-Item -LiteralPath $src -Destination $dst -Recurse -Force

    if (-not (Test-Path -LiteralPath $marker))
    {
        throw "La copia no se completo (falta $marker)."
    }

    Write-Host ""
    Write-Host "ShotSampler instalado en: $dst" -ForegroundColor Green
    Write-Host ""
    Write-Host "Ultimos pasos:"
    Write-Host "  1. Abre FL Studio."
    Write-Host "  2. Opciones -> Gestionar plugins -> Find plugins / rescanear."
    Write-Host "  3. Channel Rack -> + -> Installed -> ShotSampler."
    Write-Host ""
    Write-Host "ShotSampler es gratuito. Si te resulta util, apoya el proyecto usando AMI:"
    Write-Host "  https://play.google.com/store/apps/details?id=com.jairosoler.ami"
}
catch
{
    Write-Host "No se pudo instalar: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host "Comprueba que FL Studio (y cualquier otro host) este cerrado e intentalo de nuevo." -ForegroundColor Red
}

Read-Host "Pulsa Enter para salir"
