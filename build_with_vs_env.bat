@echo off
echo Setting up Visual Studio 2022 environment...
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"

echo Building project...
cd /D "D:\Users\dilli\AndroidStudioProjects\plasma_vk_claude\cmake-build-debug-visual-studio-claude"
"E:\Program Files\CLion 2025.2\bin\cmake\win\x64\bin\cmake.exe" --build . --target plasma_vk

pause