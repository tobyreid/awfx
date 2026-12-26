@echo off
rem Builds LightFX.dll and lfxtest.exe for x64 and x86 into out\x64 and out\x86.
setlocal
set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvarsall.bat"
cd /d "%~dp0"
for %%A in (x64 x86) do (
    if not exist out\%%A mkdir out\%%A
    cmd /c ""%VCVARS%" %%A >nul && cl /nologo /W4 /O2 /MT /LD LightFX.c /Fo:out\%%A\ /Fe:out\%%A\LightFX.dll /link /DEF:LightFX.def cfgmgr32.lib user32.lib && cl /nologo /W4 /O2 /MT lfxtest.c /Fo:out\%%A\ /Fe:out\%%A\lfxtest.exe" || exit /b 1
)
