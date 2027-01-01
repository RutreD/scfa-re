@echo off
rem Replay parity runner; see README.md. Builds the program first, which does nothing when no source of it changed.
setlocal
set "SCFA_REPLAYS=%~dp0..\..\build\replays-tool\scfa_replays.exe"
cmake -DTOOLS=ON -P "%~dp0..\replays\Build.cmake"
if not errorlevel 1 goto start
rem A runner that is going holds the old program: stop and status have to reach it.
if not exist "%SCFA_REPLAYS%" exit /b 1
echo The program could not be built again: the one that is there is started.
:start
"%SCFA_REPLAYS%" runner %*
