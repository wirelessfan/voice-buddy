@echo off
rem Run XR872 QEMU peripheral + audio self-test on Windows without bash.
setlocal
set "HERE=%~dp0"
if "%QEMU_EXE%"=="" (
    if exist "%HERE%bin\qemu-system-arm.exe" (
        set "QEMU_EXE=%HERE%bin\qemu-system-arm.exe"
    ) else (
        set "QEMU_EXE=D:\bw\qemu-riscv-ext\build-mingw-xr872\qemu-system-arm.exe"
    )
)
if "%ROM_FILE%"=="" (
    if exist "%HERE%rom\xr872_rom.bin" (
        set "ROM_FILE=%HERE%rom\xr872_rom.bin"
    ) else (
        set "ROM_FILE=%TEMP%\vb-rom\xr872_rom.bin"
    )
)
if "%FW_AXF%"=="" (
    if exist "%HERE%fw\vb_qemu.axf" (
        set "FW_AXF=%HERE%fw\vb_qemu.axf"
    ) else (
        set "FW_AXF=%HERE%fw\gcc\vb_qemu.axf"
    )
)
if "%OUT_DIR%"=="" set "OUT_DIR=%HERE%run"
if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"
if exist "%OUT_DIR%\spk.pcm" del "%OUT_DIR%\spk.pcm"
if not exist "%OUT_DIR%\sd.img" fsutil file createnew "%OUT_DIR%\sd.img" 2097152 >nul

echo Running XR872 QEMU self-test (audio + TIMER/WDG/GPIO/I2C/ADC/RTC/SPI/PWM/I2S/SD)...
"%QEMU_EXE%" -M xr872 -nographic -semihosting -audiodev none,id=a ^
    -global "xr872-soc.rom-file=%ROM_FILE%" ^
    -kernel "%FW_AXF%" ^
    -drive "if=sd,file=%OUT_DIR%\sd.img,format=raw" ^
    -global xr872-codec.mic-tone=1000 ^
    -global "xr872-codec.spk-file=%OUT_DIR%\spk.pcm" ^
    %EXTRA_QEMU_ARGS% > "%OUT_DIR%\qtest.log" 2>&1

findstr /L /C:"[qtest]" /C:"EXITCODE" "%OUT_DIR%\qtest.log"
findstr /L /C:"[qtest] passed (result 0x0)" "%OUT_DIR%\qtest.log" >nul
if errorlevel 1 (
    echo FAIL: qtest failed, see %OUT_DIR%\qtest.log
    exit /b 1
)
findstr /L /C:"EXITCODE=0" "%OUT_DIR%\qtest.log" >nul
if errorlevel 1 (
    echo FAIL: guest did not exit cleanly, see %OUT_DIR%\qtest.log
    exit /b 1
)
echo PASS: qtest passed ^(result 0x0^), EXITCODE=0. DAC output: %OUT_DIR%\spk.pcm
endlocal
