@echo off
rem Sets up the MSVC + Windows SDK headers/libs and the local LLVM toolchain, then runs the given command.
rem Usage: devenv.cmd <command> [args...]
rem Uses Visual Studio Build Tools when installed, else the unpacked copy in ..\..\buildtools (or %NHL_BUILDTOOLS%).
set "PORT_WORK=%~dp0.."
set "VCV=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCV%" goto portable
call "%VCV%" >nul || exit /b 1
goto ready
:portable
set "BT=%NHL_BUILDTOOLS%"
if not defined BT for %%I in ("%PORT_WORK%\..\..\buildtools") do set "BT=%%~fI"
set "MSVC=%BT%\VC\Tools\MSVC\14.44.35207"
set "SDKV=10.0.26100.0"
set "KIT=%BT%\Windows Kits\10"
if not exist "%MSVC%\include\vector" echo devenv: no MSVC headers (Visual Studio Build Tools, or %BT%) & exit /b 1
set "INCLUDE=%MSVC%\include;%KIT%\Include\%SDKV%\ucrt;%KIT%\Include\%SDKV%\um;%KIT%\Include\%SDKV%\shared;%KIT%\Include\%SDKV%\winrt;%KIT%\Include\%SDKV%\cppwinrt"
set "LIB=%MSVC%\lib\x64;%KIT%\Lib\%SDKV%\ucrt\x64;%KIT%\Lib\%SDKV%\um\x64"
set "VCToolsInstallDir=%MSVC%\"
set "PATH=%KIT%\bin\%SDKV%\x64;%BT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
:ready
set "PATH=%PORT_WORK%\toolchain\clang+llvm-23.1.3-x86_64-pc-windows-msvc\bin;%PATH%"
%*