@echo off
rem Builds the simulator from the service's real sources.
setlocal
if not defined VCINSTALLDIR (
  for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do call "%%I\VC\Auxiliary\Build\vcvars64.bat" >nul
)
cd /d "%~dp0"
if not defined OUT set OUT=%~dp0..\build\sim
if not exist "%OUT%" mkdir "%OUT%"
set OPT=/nologo /c /std:c++20 /EHsc /MT /O2 /W3 /I . /I ..\..\third_party\nvapi /D_CRT_SECURE_NO_WARNINGS %SIMFLAGS%
cl %OPT% /FI sim_shim.h service_sim.cpp ..\..\CecService\PipeServer.cpp /Fo"%OUT%\\" || exit /b 1
cl %OPT% /FI sim_shim.h /DCreateAllBackends=UnusedBackends ..\..\CecTest\CecDevice.cpp /Fo"%OUT%\\" || exit /b 1
cl %OPT% /FI sim_shim.h /DReadEdidFromWindows=UnusedWindowsEdid ..\..\CecTest\Edid.cpp /Fo"%OUT%\\" || exit /b 1
cl %OPT% sim_world.cpp ..\..\CecTest\ShutdownKind.cpp ..\..\CecTest\NvidiaBackend.cpp ..\..\CecTest\AmdBackend.cpp ..\..\CecTest\IntelBackend.cpp /Fo"%OUT%\\" || exit /b 1
link /nologo /OUT:"%OUT%\service_sim.exe" "%OUT%\*.obj" ..\..\third_party\nvapi\amd64\nvapi64.lib wevtapi.lib advapi32.lib user32.lib powrprof.lib setupapi.lib %SIMLINK% || exit /b 1
