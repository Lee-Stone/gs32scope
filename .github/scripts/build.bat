@echo off
setlocal EnableExtensions
chcp 65001 >nul

title GS32Scope Release Build

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..\..") do set "REPO_DIR=%%~fI"

set "RELEASE_VERSION=V1.0.0"
set "NO_PAUSE=0"

:parse_args
if "%~1"=="" goto args_done
if /I "%~1"=="--no-pause" (
    set "NO_PAUSE=1"
    shift /1
    goto parse_args
)
set "RELEASE_VERSION=%~1"
shift /1
goto parse_args

:args_done
echo ============================================================================
echo   GS32Scope 本地编译打包脚本
echo ============================================================================
echo   项目目录 : %REPO_DIR%
echo   目标版本 : %RELEASE_VERSION%
echo ============================================================================
echo.

rem ---------------------------------------------------------------------------
rem [1/6] 检查 PowerShell、版本号与仓库关键文件
rem ---------------------------------------------------------------------------
echo [1/6] 检查版本号、仓库文件与运行进程...

set "PS_EXE="
where pwsh.exe >nul 2>&1 && set "PS_EXE=pwsh.exe"
if not defined PS_EXE (
    where powershell.exe >nul 2>&1 && set "PS_EXE=powershell.exe"
)
if not defined PS_EXE (
    echo [错误] 未在 PATH 中找到 pwsh.exe 或 powershell.exe。
    goto fail
)

set "NORM_VERSION="
for /f "usebackq delims=" %%V in (`%PS_EXE% -NoProfile -Command "$v = '%RELEASE_VERSION%'.Trim(); if ($v -match '^[vV]?(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') { 'V' + $v.TrimStart('v','V') } else { exit 1 }"`) do set "NORM_VERSION=%%V"
if errorlevel 1 (
    echo [错误] 版本号格式无效："%RELEASE_VERSION%"，请使用 V1.0.0 格式。
    goto fail
)
if not defined NORM_VERSION (
    echo [错误] 版本号格式无效："%RELEASE_VERSION%"，请使用 V1.0.0 格式。
    goto fail
)
set "RELEASE_VERSION=%NORM_VERSION%"
set "PACKAGE_NAME=GS32Scope %RELEASE_VERSION%"
set "BUILD_DIR=%REPO_DIR%\build-release"
set "OUTPUT_DIR=%REPO_DIR%\%PACKAGE_NAME%"
set "ZIP_PATH=%REPO_DIR%\%PACKAGE_NAME%.zip"

echo   规范版本 : %RELEASE_VERSION%
echo   输出目录 : %OUTPUT_DIR%
echo   发行压缩 : %ZIP_PATH%

for %%F in (
    "CMakeLists.txt"
    "README.md"
    "README.pdf"
    "LICENSE"
    "imgui.ini"
    ".github\scripts\package-windows.ps1"
    "gs32link\drivers\GS32Scope\GS32Scope.c"
    "gs32link\drivers\GS32Scope\GS32Scope.h"
    "gs32link\drivers\GS32Scope\GS32ScopeRecorder.c"
    "gs32link\drivers\GS32Scope\GS32ScopeRecorder.h"
) do (
    if not exist "%REPO_DIR%\%%~F" (
        echo [错误] 缺少仓库必需文件：%%~F
        goto fail
    )
)

%PS_EXE% -NoProfile -Command "$p = '%REPO_DIR%\README.pdf'; $b = [System.IO.File]::ReadAllBytes($p); if ($b.Length -lt 5 -or [System.Text.Encoding]::ASCII.GetString($b, 0, 5) -ne '%%PDF-') { throw 'README.pdf is not a valid PDF file' }"
if errorlevel 1 (
    echo [错误] README.pdf 文件头校验失败，请先从 README.md 重新导出有效的 PDF。
    goto fail
)

%PS_EXE% -NoProfile -Command "$procs = @(Get-Process | Where-Object { $_.ProcessName -like 'GS32Scope*' }); if ($procs.Count -gt 0) { Write-Error ('检测到正在运行的 GS32Scope 进程 (PID: ' + (($procs | ForEach-Object Id) -join ', ') + ')，请先关闭后再编译。'); exit 1 }"
if errorlevel 1 goto fail

echo   仓库文件与 README.pdf 校验通过。
echo.

rem ---------------------------------------------------------------------------
rem [2/6] 检查编译工具链（CMake >= 3.16、MinGW-w64 x64、mingw32-make、运行库 DLL）
rem ---------------------------------------------------------------------------
echo [2/6] 检查编译环境与工具链...

set "CMAKE_EXE="
if defined GS32_CMAKE_EXE if exist "%GS32_CMAKE_EXE%" set "CMAKE_EXE=%GS32_CMAKE_EXE%"
if not defined CMAKE_EXE (
    for /f "delims=" %%I in ('where cmake.exe 2^>nul') do if not defined CMAKE_EXE set "CMAKE_EXE=%%~fI"
)
if not defined CMAKE_EXE (
    for %%P in (
        "C:\msys64\ucrt64\bin\cmake.exe"
        "C:\msys64\mingw64\bin\cmake.exe"
        "C:\Program Files\CMake\bin\cmake.exe"
        "C:\Program Files (x86)\CMake\bin\cmake.exe"
        "C:\Qt\Tools\CMake_64\bin\cmake.exe"
        "C:\Qt\Tools\CMake\bin\cmake.exe"
        "D:\msys64\ucrt64\bin\cmake.exe"
        "D:\msys64\mingw64\bin\cmake.exe"
        "%REPO_DIR%\.zcode\tools\cmake\cmake\data\bin\cmake.exe"
        "%REPO_DIR%\.zcode\tools\cmake\bin\cmake.exe"
    ) do (
        if not defined CMAKE_EXE if exist "%%~P" set "CMAKE_EXE=%%~fP"
    )
)
if not defined CMAKE_EXE (
    echo [错误] 未找到 cmake.exe。
    echo        请安装 CMake ^>= 3.16（或 MSYS2 UCRT64 的 mingw-w64-ucrt-x86_64-cmake）并加入 PATH，
    echo        也可通过环境变量 GS32_CMAKE_EXE 指定 cmake.exe 路径。
    goto fail
)

set "MINGW_BIN="
if defined GS32_MINGW_BIN call :try_mingw_bin "%GS32_MINGW_BIN%"
if not defined MINGW_BIN (
    for /f "delims=" %%I in ('where g++.exe 2^>nul') do (
        if not defined MINGW_BIN call :try_mingw_bin "%%~dpI"
    )
)
if not defined MINGW_BIN (
    for %%D in (
        "C:\msys64\ucrt64\bin"
        "C:\msys64\mingw64\bin"
        "D:\msys64\ucrt64\bin"
        "D:\msys64\mingw64\bin"
        "C:\mingw64\bin"
        "D:\mingw64\bin"
    ) do (
        if not defined MINGW_BIN call :try_mingw_bin "%%~D"
    )
)
if not defined MINGW_BIN (
    for /f "delims=" %%D in ('dir /b /ad /o-n "C:\Qt\Tools\mingw*_64" 2^>nul') do (
        if not defined MINGW_BIN call :try_mingw_bin "C:\Qt\Tools\%%D\bin"
    )
)
if not defined MINGW_BIN (
    for /f "delims=" %%D in ('dir /b /ad /o-n "D:\Qt\Tools\mingw*_64" 2^>nul') do (
        if not defined MINGW_BIN call :try_mingw_bin "D:\Qt\Tools\%%D\bin"
    )
)
if not defined MINGW_BIN (
    echo [错误] 未找到完整的 MinGW-w64 x64 工具链（gcc.exe、g++.exe、mingw32-make.exe 及运行库 DLL）。
    echo        请安装 MSYS2 UCRT64（mingw-w64-ucrt-x86_64-gcc、mingw-w64-ucrt-x86_64-make）或 Qt MinGW x64，
    echo        也可通过环境变量 GS32_MINGW_BIN 指定 MinGW 的 bin 目录。
    goto fail
)

set "GCC_EXE=%MINGW_BIN%\gcc.exe"
set "GXX_EXE=%MINGW_BIN%\g++.exe"
set "MAKE_EXE=%MINGW_BIN%\mingw32-make.exe"
set "PATH=%MINGW_BIN%;%PATH%"

set "CMAKE_VER="
for /f "delims=" %%L in ('""%CMAKE_EXE%" --version"') do (
    if not defined CMAKE_VER set "CMAKE_VER=%%L"
)
set "GXX_VER="
for /f "delims=" %%L in ('""%GXX_EXE%" --version"') do (
    if not defined GXX_VER set "GXX_VER=%%L"
)
set "GXX_TARGET="
for /f "delims=" %%L in ('""%GXX_EXE%" -dumpmachine"') do set "GXX_TARGET=%%L"
set "PS_VER="
for /f "usebackq delims=" %%L in (`%PS_EXE% -NoProfile -Command "$PSVersionTable.PSVersion.ToString()"`) do set "PS_VER=%%L"

echo   PowerShell : %PS_EXE% ^(v%PS_VER%^)
echo   CMake      : %CMAKE_EXE% ^(%CMAKE_VER%^)
echo   MinGW 目录 : %MINGW_BIN%
echo   编译器     : %GXX_VER%
echo   目标架构   : %GXX_TARGET%

%PS_EXE% -NoProfile -Command "$s = '%CMAKE_VER%'; if ($s -match '(\d+)\.(\d+)') { $v = [version]\"$($Matches[1]).$($Matches[2])\"; if ($v -lt [version]'3.16') { throw \"CMake $v is below minimum required 3.16\" } } else { throw \"Unable to parse CMake version: $s\" }"
if errorlevel 1 (
    echo [错误] CMake 版本过低，至少需要 3.16。
    goto fail
)

echo %GXX_TARGET% | findstr /I "x86_64" >nul
if errorlevel 1 (
    echo [错误] 当前编译器目标架构不是 64 位 x86_64（%GXX_TARGET%），请使用 MinGW-w64 x64。
    goto fail
)

set "JOBS=%NUMBER_OF_PROCESSORS%"
if not defined JOBS set "JOBS=4"
echo   并行线程数 : %JOBS%
echo.

rem ---------------------------------------------------------------------------
rem [3/6] 配置 CMake
rem ---------------------------------------------------------------------------
echo [3/6] 配置 CMake...

if exist "%BUILD_DIR%\CMakeCache.txt" (
    findstr /C:"GS32SCOPE_RELEASE_VERSION:STRING=%RELEASE_VERSION%" "%BUILD_DIR%\CMakeCache.txt" >nul 2>&1
    if errorlevel 1 (
        echo   检测到目标版本变更，清理旧构建目录...
        rmdir /s /q "%BUILD_DIR%"
    )
)
if exist "%BUILD_DIR%\CMakeCache.txt" (
    %PS_EXE% -NoProfile -Command "$c = Get-Content -Raw '%BUILD_DIR%\CMakeCache.txt'; $want = ('%GXX_EXE%').Replace('\','/'); if ($c -notmatch [regex]::Escape($want)) { exit 1 }"
    if errorlevel 1 (
        echo   检测到编译器路径变更，清理旧构建目录...
        rmdir /s /q "%BUILD_DIR%"
    )
)

"%CMAKE_EXE%" -S "%REPO_DIR%" -B "%BUILD_DIR%" -G "MinGW Makefiles" ^
    -DCMAKE_BUILD_TYPE=Release ^
    "-DCMAKE_C_COMPILER=%GCC_EXE%" ^
    "-DCMAKE_CXX_COMPILER=%GXX_EXE%" ^
    "-DCMAKE_MAKE_PROGRAM=%MAKE_EXE%" ^
    "-DGS32SCOPE_RELEASE_VERSION=%RELEASE_VERSION%"
if errorlevel 1 (
    echo [错误] CMake 配置失败。
    goto fail
)
echo.

rem ---------------------------------------------------------------------------
rem [4/6] 编译 Release 目标
rem ---------------------------------------------------------------------------
echo [4/6] 正在编译 %PACKAGE_NAME%...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --parallel %JOBS%
if errorlevel 1 (
    echo [错误] 编译失败。
    goto fail
)
echo.

rem ---------------------------------------------------------------------------
rem [5/6] 组装发行目录并执行冒烟测试
rem ---------------------------------------------------------------------------
echo [5/6] 组装发行目录 "%OUTPUT_DIR%" 并执行冒烟测试...

if exist "%OUTPUT_DIR%" (
    echo   清理已存在的输出目录：%OUTPUT_DIR%
    rmdir /s /q "%OUTPUT_DIR%"
    if exist "%OUTPUT_DIR%" (
        echo [错误] 无法清理已有输出目录（可能存在文件占用）：%OUTPUT_DIR%
        goto fail
    )
)
if exist "%ZIP_PATH%" (
    echo   清理已存在的压缩包：%ZIP_PATH%
    del /f /q "%ZIP_PATH%"
    if exist "%ZIP_PATH%" (
        echo [错误] 无法清理已有压缩包（可能存在文件占用）：%ZIP_PATH%
        goto fail
    )
)

%PS_EXE% -NoProfile -ExecutionPolicy Bypass -File "%REPO_DIR%\.github\scripts\package-windows.ps1" ^
    -BuildDirectory "%BUILD_DIR%" ^
    -OutputDirectory "%OUTPUT_DIR%" ^
    -Version "%RELEASE_VERSION%"
if errorlevel 1 (
    echo [错误] 发行目录组装或冒烟测试失败。
    goto fail
)
echo.

rem ---------------------------------------------------------------------------
rem [6/6] 生成并校验发行 ZIP 压缩包
rem ---------------------------------------------------------------------------
echo [6/6] 生成并校验发行压缩包 "%ZIP_PATH%"...

%PS_EXE% -NoProfile -ExecutionPolicy Bypass -Command ^
    "$ErrorActionPreference = 'Stop'; " ^
    "Add-Type -AssemblyName System.IO.Compression.FileSystem; " ^
    "$folder = '%OUTPUT_DIR%'; " ^
    "$zip = '%ZIP_PATH%'; " ^
    "$pkg = '%PACKAGE_NAME%'; " ^
    "$manual = 'GS32Scope' + [char]0x7528 + [char]0x6237 + [char]0x624B + [char]0x518C + '.pdf'; " ^
    "Compress-Archive -Path (Join-Path $folder '*') -DestinationPath $zip -Force; " ^
    "$archive = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $zip)); " ^
    "try { " ^
    "  $entries = @{}; " ^
    "  foreach ($entry in $archive.Entries) { $entries[$entry.FullName.Replace('\', '/')] = $entry.Length }; " ^
    "  foreach ($file in @(\"$pkg.exe\", $manual, 'drivers/GS32Scope/GS32Scope.c', 'drivers/GS32Scope/GS32Scope.h', 'drivers/GS32Scope/GS32ScopeRecorder.c', 'drivers/GS32Scope/GS32ScopeRecorder.h')) { " ^
    "    if (!$entries.ContainsKey($file) -or $entries[$file] -le 0) { throw \"File missing from release ZIP: $file\" } " ^
    "  }; " ^
    "  if ($entries.ContainsKey('drivers/GS32Scope/README.md')) { throw 'Unexpected drivers/GS32Scope/README.md in release ZIP' }; " ^
    "  $sizeMB = [math]::Round((Get-Item -LiteralPath $zip).Length / 1MB, 2); " ^
    "  Write-Output \"Passed: verified ZIP archive ($($entries.Count) entries, $sizeMB MB)\" " ^
    "} finally { $archive.Dispose() }"
if errorlevel 1 (
    echo [错误] 发行压缩包生成或校验失败。
    goto fail
)

echo.
echo ============================================================================
echo   编译打包成功：%PACKAGE_NAME%
echo ============================================================================
echo   发行目录   : %OUTPUT_DIR%
echo   可执行文件 : %OUTPUT_DIR%\%PACKAGE_NAME%.exe
echo   压缩包     : %ZIP_PATH%
echo ============================================================================
echo.
if "%NO_PAUSE%"=="0" pause
exit /b 0

:try_mingw_bin
set "CAND=%~1"
if "%CAND:~-1%"=="\" set "CAND=%CAND:~0,-1%"
if not exist "%CAND%\gcc.exe" exit /b 0
if not exist "%CAND%\g++.exe" exit /b 0
if not exist "%CAND%\mingw32-make.exe" exit /b 0
if not exist "%CAND%\libgcc_s_seh-1.dll" exit /b 0
if not exist "%CAND%\libstdc++-6.dll" exit /b 0
if not exist "%CAND%\libwinpthread-1.dll" exit /b 0
set "MINGW_BIN=%CAND%"
exit /b 0

:fail
echo.
echo ============================================================================
echo   编译打包失败，请根据上方错误信息排查环境或源码问题。
echo ============================================================================
echo.
if "%NO_PAUSE%"=="0" pause
exit /b 1
