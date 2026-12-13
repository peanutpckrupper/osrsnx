@echo off
rem Builds osrsnx-signin.exe with the C# compiler that ships with Windows (.NET Framework 4.x).
setlocal
cd /d "%~dp0"
set CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe
if not exist "%CSC%" set CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe
if not exist "%CSC%" (
  echo The .NET Framework 4 C# compiler was not found in %WINDIR%\Microsoft.NET.
  exit /b 1
)
"%CSC%" /nologo /target:winexe /optimize+ /r:System.Windows.Forms.dll /r:System.Drawing.dll /out:osrsnx-signin.exe osrsnx-signin.cs
if errorlevel 1 exit /b 1
echo Built %~dp0osrsnx-signin.exe
