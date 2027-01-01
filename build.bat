@echo off
rem build.bat        builds BLCIT2.exe
rem build.bat test   builds and runs every test, all parts at the same time
rem build.bat shots  builds build\shots.exe, the same app without the screenshot block
setlocal
cd /d "%~dp0"
where clang >nul 2>nul || for /d %%d in ("%USERPROFILE%\c-tools\llvm-mingw*") do set "PATH=%%d\bin;%PATH%"
where clang >nul 2>nul || (echo clang not found. Get llvm-mingw from https://github.com/mstorsjo/llvm-mingw & exit /b 1)
set "F=-std=c11 -fms-extensions -O2 -Wall -Wextra -Wno-missing-field-initializers -static"
set "ENGINE=src\crypto.c src\qr.c src\vault.c src\view.c src\core.c src\json.c src\xlsx.c src\zip.c src\blackbox.c"
set "LIBS=-lbcrypt -lcomctl32 -lcomdlg32 -lshell32 -lshlwapi -lgdi32 -luser32 -ladvapi32 -lole32 -loleaut32 -luuid -luxtheme -lwtsapi32 -luserenv"
set "KID=src\kid.c src\gz.c src\json.c src\xlsx.c -lbcrypt"
if not exist build mkdir build
rem the locked-down helper, which travels inside BLCIT2.exe
clang %F% -s -mwindows %KID% -o build\kid.exe || exit /b 1
if /i "%~1"=="test" goto test
if not exist assets\app.ico (
  clang %F% tools\mkicon.c -o build\mkicon.exe || exit /b 1
  build\mkicon.exe assets\app.ico || exit /b 1
)
windres -Isrc src\app.rc -O coff -o build\app.o || exit /b 1
set "OUT=BLCIT2.exe" & set "X="
if /i "%~1"=="shots" set "OUT=build\shots.exe" & set "X=-DBLCIT_CAPTURE"
clang %F% %X% -s -municode -mwindows src\main.c src\grid.c src\text.c src\image.c src\strip.c %ENGINE% build\app.o -o %OUT% %LIBS% || exit /b 1
echo Built %OUT%
exit /b 0
:test
clang %F% -s -mwindows tests\liar.c -o build\liar.exe || exit /b 1
clang %F% -s -mwindows tests\escape.c -o build\escape.exe -ladvapi32 -lws2_32 || exit /b 1
clang %F% -Wno-sign-compare -municode tests\test.c %ENGINE% -Isrc -o build\test.exe %LIBS% -lpsapi -lws2_32 || exit /b 1
del /q build\*.log build\*.ok 2>nul
if exist build\t rmdir /s /q build\t
python -I tests\make.py build\t || (echo The tests need Python 3 & exit /b 1)
set "BAD="
rem two groups, so that the slow parts do not starve the others
call :group basics fixes vault view tables excel archives box limit escape blackbox torn0 torn1 torn2 torn3 torn4
call :group deflate merge convert tries hurt1 hurt2 crash1 crash2 crash3 crash4
if defined BAD (echo SOME TESTS FAILED & exit /b 1)
python -I tests\make.py build\t check || exit /b 1
echo All tests passed
exit /b 0
:group
for %%p in (%*) do start "" /b cmd /c "build\test.exe build\t %%p > build\%%p.log 2>&1 && echo ok> build\%%p.ok & echo done> build\%%p.end.log"
:wait
ping -n 2 127.0.0.1 >nul
for %%p in (%*) do if not exist build\%%p.end.log goto wait
for %%p in (%*) do (type build\%%p.log & if not exist build\%%p.ok set "BAD=1")
exit /b 0
