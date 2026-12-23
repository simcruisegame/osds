@echo off
rem Builds and runs the tests of World/OsdsBeingBrain.h without Unreal: build.bat <folder for the output>
rem The line "vswhere.exe is not recognized" is harmless.
if "%~1"=="" ( echo usage: build.bat ^<output folder^> & exit /b 2 )
if not exist "%~1" mkdir "%~1"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /I"%~dp0..\..\..\Source\OSDS\Public" /I"%~dp0..\..\..\Source\OSDS\Private\World" /Fo"%~1\being_test.obj" /Fe"%~1\being_test.exe" "%~dp0being_test.cpp" || exit /b 1
"%~1\being_test.exe"
