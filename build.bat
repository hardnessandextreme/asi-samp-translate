@echo off
rem Compila y prueba el motor (selftest.exe) y compila build\samp-translate.asi (x86).
rem Si la variable GTA_SA_DIR apunta a la carpeta del juego, ademas lo copia ahi.
rem   build.bat         -> pruebas de texto, sin red
rem   build.bat live    -> ademas traduce ejemplos reales con Google y Claude (gasta centavos)
setlocal EnableDelayedExpansion
set "GAME=%GTA_SA_DIR%"
cd /d "%~dp0"

rem Delayed expansion: el ")" de ProgramFiles(x86) rompe el for si se expande con %%.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not exist "!VS!\VC\Auxiliary\Build\vcvarsall.bat" (echo No encuentro Visual Studio C++ & exit /b 1)
call "!VS!\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul 2>&1 || exit /b 1

if not exist build mkdir build
set "CFLAGS=/nologo /O2 /MT /utf-8 /W3 /EHsc /std:c++17 /Ithird_party\minhook\include /Fobuild\"
set "LIBS=winhttp.lib advapi32.lib shell32.lib"

cl %CFLAGS% tests\selftest.cpp src\engine.cpp src\chatlog.cpp %LIBS% /link /OUT:build\selftest.exe >build\selftest-build.txt || (type build\selftest-build.txt & exit /b 1)
if /i "%1"=="live" (build\selftest.exe --live || exit /b 1) else (build\selftest.exe || exit /b 1)

cl %CFLAGS% /LD src\main.cpp src\engine.cpp src\chatlog.cpp ^
   third_party\minhook\src\hook.c third_party\minhook\src\buffer.c ^
   third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde32.c ^
   %LIBS% /link /OUT:build\samp-translate.asi >build\asi-build.txt || (type build\asi-build.txt & exit /b 1)

if "%GAME%"=="" (echo OK: build\samp-translate.asi ^(define GTA_SA_DIR para copiarlo al juego^) & exit /b 0)

rem Con el juego abierto el .asi esta bloqueado, pero Windows deja renombrarlo: se aparta (sin extension .asi,
rem para que no se cargue) y se copia el nuevo, que entra al reiniciar el juego.
del "%GAME%\samp-translate.old" >nul 2>&1
copy /y build\samp-translate.asi "%GAME%\" >nul 2>&1 && (echo OK: "%GAME%\samp-translate.asi" & exit /b 0)
move /y "%GAME%\samp-translate.asi" "%GAME%\samp-translate.old" >nul || (echo No pude reemplazar el .asi del juego & exit /b 1)
copy /y build\samp-translate.asi "%GAME%\" >nul || (echo No pude copiar al juego & exit /b 1)
echo OK, pero el juego esta abierto: REINICIALO para usar la version nueva.
