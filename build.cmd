@echo off
setlocal
if not defined CREO_TOOLKIT (
    echo Set CREO_TOOLKIT to the Creo 12.4 Common Files\protoolkit directory.
    exit /b 1
)
where cl >nul 2>nul || (echo Run in the x64 Native Tools Command Prompt for Visual Studio. & exit /b 1)
cd /d "%~dp0"
if not exist build mkdir build
if not exist bin\current mkdir bin\current
cd build
cl /nologo /EHsc /std:c++17 /utf-8 /MD /LD /DPRO_MACHINE=36 /DPRO_OS=4 /I"%CREO_TOOLKIT%\includes" ..\src\plugin.cpp /link /out:..\bin\current\EditBackup.dll /LIBPATH:"%CREO_TOOLKIT%\x86e_win64\lib" protk_dllmd_NU.lib ucore.lib udata.lib kernel32.lib user32.lib wsock32.lib advapi32.lib mpr.lib winspool.lib netapi32.lib psapi.lib gdi32.lib shell32.lib comdlg32.lib ole32.lib ws2_32.lib
exit /b %errorlevel%