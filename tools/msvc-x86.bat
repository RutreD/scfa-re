@echo off
rem scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
rem Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
rem
rem Readies this command prompt for 32-bit builds with cl, for the build.bat of the tools beside it.
rem VCToolsInstallDir chooses the MSVC when it is set, as the workflows do. Else the newest Visual Studio here is used.
where cl >nul 2>nul && exit /b 0
set "MSVC_X86_VCVARS="
set "MSVC_X86_VERSION="
if defined VCToolsInstallDir (
  set "MSVC_X86_VCVARS=%VCToolsInstallDir%..\..\..\Auxiliary\Build\vcvarsamd64_x86.bat"
  for %%I in ("%VCToolsInstallDir%.") do set "MSVC_X86_VERSION=-vcvars_ver=%%~nxI"
) else (
  for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "MSVC_X86_VCVARS=%%I\VC\Auxiliary\Build\vcvarsamd64_x86.bat"
)
if not defined MSVC_X86_VCVARS ( echo no Visual Studio with the C++ tools here & exit /b 1 )
call "%MSVC_X86_VCVARS%" %MSVC_X86_VERSION% >nul
where cl >nul 2>nul || ( echo "%MSVC_X86_VCVARS%" failed & exit /b 1 )
exit /b 0
