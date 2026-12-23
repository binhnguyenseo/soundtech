@echo off
cd /d "%~dp0"
cmake -B build -A x64 || goto loi
cmake --build build --config Release || goto loi
start "" "build\Soundtech_artefacts\Release"
pause
exit /b 0
:loi
echo BUILD LOI - hay chup man hinh nay gui lai
pause
