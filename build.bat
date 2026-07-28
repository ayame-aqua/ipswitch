@echo off
setlocal EnableExtensions

where g++ >nul 2>&1
if errorlevel 1 (
    echo [FAIL] 未找到 g++，请先安装 MinGW-w64 并加入 PATH。
    echo.
    echo 推荐: MSYS2 安装后执行 pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-make
    echo 然后将 C:\msys64\mingw64\bin 加入 PATH，在本目录执行: mingw32-make
    exit /b 1
)

where mingw32-make >nul 2>&1
if errorlevel 1 (
    where make >nul 2>&1
    if errorlevel 1 (
        echo [FAIL] 未找到 mingw32-make / make
        exit /b 1
    )
    make
) else (
    mingw32-make
)

if errorlevel 1 (
    echo [FAIL] 编译失败
    exit /b 1
)

echo.
echo [OK] 已生成 IPSwitch.exe
echo 请右键 -^> 以管理员身份运行 IPSwitch.exe
exit /b 0
