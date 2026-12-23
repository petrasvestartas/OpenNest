@echo off
REM OpenNest C# example - Windows. Builds the engine Program.cs imports from source, then runs.
if not exist OpenNest git clone --depth 1 https://github.com/petrasvestartas/OpenNest.git || exit /b 1
dotnet build -c Release || exit /b 1
call :engine nfp_nest          opennest_cpp          || exit /b 1
call :engine nest_physics      nest_physics_cpp      || exit /b 1
call :engine nest_constructive nest_constructive_cpp || exit /b 1
call :engine nest_spectral     nest_spectral_cpp     || exit /b 1
dotnet bin\Release\net8.0\example.dll
exit /b

:engine
findstr /C:"DllImport(\"%1\"" Program.cs >nul || findstr /R /C:"^// engines:.*%1" Program.cs >nul || exit /b 0
cmake -S OpenNest/src/%2 -B OpenNest/src/%2/build -A x64 || exit /b 1
cmake --build OpenNest/src/%2/build --config Release --target %1 || exit /b 1
copy /Y OpenNest\src\%2\build\Release\%1.dll bin\Release\net8.0\ >nul
exit /b
