@echo off
rem Builds the World Sense test and audit programs without Unreal: build.bat <folder for the output>
rem The line "vswhere.exe is not recognized" is harmless.
if "%~1"=="" ( echo usage: build.bat ^<output folder^> & exit /b 2 )
if not exist "%~1" mkdir "%~1"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
set CORE=%~dp0..\..\..\Source\OSDS\Public\Knowledge
for %%P in (sense_test sense_audit) do (
  if exist "%~dp0%%P.cpp" (
    cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /I"%CORE%" /Fo"%~1\%%P.obj" /Fe"%~1\%%P.exe" "%~dp0%%P.cpp" || exit /b 1
  )
)
