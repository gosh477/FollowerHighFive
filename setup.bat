@echo off
rem Downloads the pinned CommonLibSSE-NG release, then builds the DLL.
cd /d "%~dp0"
if not exist lib\commonlibsse-ng\xmake.lua (
    git clone --depth 1 --branch v22.8.0 --recurse-submodules --shallow-submodules https://github.com/alandtse/CommonLibVR.git lib\commonlibsse-ng || goto :fail
)
set COMMONLIB_PREBUILT=1
xmake f -y -p windows -a x64 -m releasedbg || goto :fail
xmake build -y FollowerHighFive || goto :fail
copy /y build\windows\x64\releasedbg\FollowerHighFive.dll dist\SKSE\Plugins\ || goto :fail
echo.
echo Done. Zip the SKSE folder inside "dist" and install it with your mod manager.
pause
exit /b 0
:fail
echo.
echo Build failed. Copy the first error above and send it to Claude.
pause
exit /b 1
