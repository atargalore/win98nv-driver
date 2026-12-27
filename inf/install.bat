@echo off
REM SPDX-License-Identifier: MIT
REM NV9X Windows 98 SE Driver Staging Script (GA102 / AD10x)

echo ================================================================
echo  NV9X Windows 98 SE Graphics Driver Staging Utility
echo ================================================================
echo.

if not exist C:\DRIVERS\nul md C:\DRIVERS
if not exist C:\DRIVERS\NV9X\nul md C:\DRIVERS\NV9X

echo Copying package files to C:\DRIVERS\NV9X ...
copy NV9X.VXD    C:\DRIVERS\NV9X\ >nul
copy NV9X.DRV    C:\DRIVERS\NV9X\ >nul
copy NVDD32.DLL  C:\DRIVERS\NV9X\ >nul
copy NVGL9X.DLL  C:\DRIVERS\NV9X\ >nul
copy SGL.DLL     C:\DRIVERS\NV9X\ >nul
copy SGLHW.INI   C:\DRIVERS\NV9X\ >nul
copy VBEAF.DRV   C:\DRIVERS\NV9X\ >nul
copy GLIDE2X.OVL C:\DRIVERS\NV9X\ >nul
copy GLIDE2X.DLL C:\DRIVERS\NV9X\ >nul
copy GLIDE3X.DLL C:\DRIVERS\NV9X\ >nul
copy NV9X.CPL    C:\DRIVERS\NV9X\ >nul
copy NV9X.INF    C:\DRIVERS\NV9X\ >nul
copy INSTALL.BAT C:\DRIVERS\NV9X\ >nul

if exist GSPGA10X.BIN (
    echo Staging GSPGA10X.BIN to C:\WINDOWS\SYSTEM\ ...
    copy GSPGA10X.BIN C:\WINDOWS\SYSTEM\GSPGA10X.BIN >nul
) else (
    echo WARNING: GSPGA10X.BIN not found in current directory.
    if not exist C:\WINDOWS\SYSTEM\GSPGA10X.BIN (
        echo Extract GSPGA10X.BIN using tools\extract_gsp_firmware.py and copy it
        echo to C:\WINDOWS\SYSTEM\GSPGA10X.BIN before booting NV9X.
    )
)

echo.
echo Staging complete.
echo Next steps in Windows 98 SE:
echo   1. Open Device Manager -^> Display adapters -^> Update Driver.
echo   2. Choose "Have Disk..." and select C:\DRIVERS\NV9X\NV9X.INF.
echo   3. Ensure CSM/Legacy BIOS boot, Above 4G Decoding=Disabled, ReBAR=Disabled.
echo   4. Reboot. Diagnostic log writes to C:\NV9XBOOT.LOG.
echo.
