@echo off
title Instalar ShotSampler en FL Studio
rem Instala o actualiza ShotSampler.vst3 en C:\Program Files\Common Files\VST3.
rem Pide permisos de administrador (UAC). Cierra FL Studio antes de ejecutarlo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Instalar-ShotSampler.ps1"
if errorlevel 1 pause
