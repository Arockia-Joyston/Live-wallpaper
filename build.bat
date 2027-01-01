@echo off
setlocal
set "target=%~1"
if not defined target set "target=x64"
set "arch_flag="
if /i "%target%"=="x86" set "arch_flag=/arch:SSE2"
if /i not "%target%"=="x64" if /i not "%target%"=="x86" (
    echo Usage: build.bat [x64^|x86]
    exit /b 2
)
if not "%~2"=="" exit /b 2
if defined VSCMD_ARG_TGT_ARCH if /i not "%VSCMD_ARG_TGT_ARCH%"=="%target%" (
    echo Use a VS 2022 developer prompt targeting %target%.
    exit /b 2
)
for %%T in (cl.exe rc.exe link.exe dumpbin.exe findstr.exe) do (
    where %%T >nul 2>nul
    if errorlevel 1 (
        echo %%T was not found. Open a VS 2022 developer prompt with Desktop development with C++.
        exit /b 2
    )
)

pushd "%~dp0" || exit /b 1
set "out=build\%target%"
if not exist "%out%\" (
    mkdir "%out%" || goto :failed
)

rc.exe /nologo /fo "%out%\motile.res" motile.rc || goto :failed
cl.exe /nologo /std:c++17 /W4 /WX /permissive- /O1 /Os /GL /Gy /GS- /MT /DNDEBUG /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /EHsc- %arch_flag% /Fo"%out%\\" /Fe"%out%\motile.exe" main.cpp desktop.cpp player.cpp render_cpu.cpp render_igpu.cpp rules.cpp settings.cpp gpu_select.cpp ui.cpp preview.cpp drop.cpp tray_drop.cpp "%out%\motile.res" /link /LTCG /OPT:REF /OPT:ICF /MERGE:.rdata=.text /SUBSYSTEM:WINDOWS /MANIFEST:NO /MACHINE:%target% kernel32.lib user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib oleaut32.lib comdlg32.lib mfuuid.lib wtsapi32.lib wbemuuid.lib || goto :failed

for %%F in ("%out%\motile.exe") do (
    echo motile.exe ^(%target%^): %%~zF bytes
    if %%~zF GEQ 1000000 (
        echo ERROR: motile.exe must be smaller than 1 MB.
        goto :failed
    )
)
dumpbin.exe /imports "%out%\motile.exe" > "%out%\imports.txt" || goto :failed
findstr.exe /i /l /c:"ws2_32.dll" /c:"wsock32.dll" /c:"winhttp.dll" /c:"wininet.dll" /c:"urlmon.dll" /c:"dnsapi.dll" /c:"mswsock.dll" "%out%\imports.txt" >nul
if errorlevel 2 goto :failed
if not errorlevel 1 (
    echo ERROR: Networking DLL detected in the import table.
    goto :failed
)
findstr.exe /i /l /c:"d3d11.dll" /c:"d3d12.dll" /c:"dxgi.dll" /c:"dxcore.dll" /c:"dcomp.dll" "%out%\imports.txt" >nul
if errorlevel 2 goto :failed
if not errorlevel 1 (
    echo ERROR: A GPU DLL is linked into the executable imports.
    goto :failed
)
echo Import checks passed. Report: %out%\imports.txt
popd
exit /b 0

:failed
popd
exit /b 1
