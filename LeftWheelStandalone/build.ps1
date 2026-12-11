param([string]$ToolDir, [string]$CmsisDir, [switch]$Diagnostic, [switch]$HallOnly,
      [switch]$Speed20, [ValidateSet(80,96,112,128)][int]$SpeedCeiling=80, [switch]$VerifyDrive,
      [switch]$DualBench, [switch]$UartDiag, [switch]$RemoteControl)
$ErrorActionPreference = "Stop"
if (!$ToolDir) {
    $ToolDir = (Get-ChildItem 'C:/ST/STM32CubeIDE*/STM32CubeIDE/plugins/*gnu-tools-for-stm32*/tools/bin/arm-none-eabi-gcc.exe' | Select-Object -Last 1).DirectoryName
}
if (!$CmsisDir) {
    $CmsisDir = $env:STM32_CMSIS_DIR
    if (!$CmsisDir) { throw "Pass -CmsisDir or set STM32_CMSIS_DIR" }
}
Push-Location $PSScriptRoot
try {
    $name = "left_wheel"
    $source = "main.c"
    $defines = @()
    if ($RemoteControl) {
        if ($UartDiag -or $DualBench -or $Speed20 -or $VerifyDrive -or $Diagnostic -or $HallOnly -or $PSBoundParameters.ContainsKey("SpeedCeiling")) {
            throw "RemoteControl selects a dedicated dual-wheel build"
        }
        $name = "dual_wheel_uart4_hold_96"
        $defines = @("-DDUAL_BENCH", "-DREMOTE_CONTROL", "-DSTOP_LOG", "-DSPEED_CEILING=112")
    }
    if ($UartDiag) {
        if ($DualBench -or $Speed20 -or $VerifyDrive -or $Diagnostic -or $HallOnly -or $PSBoundParameters.ContainsKey("SpeedCeiling")) {
            throw "UartDiag is a standalone diagnostic image"
        }
        $source = "uart_diag.c"
        $name = "uart_diag"
    }
    if ($DualBench) {
        if ($Speed20 -or $VerifyDrive -or $HallOnly -or $Diagnostic -or $PSBoundParameters.ContainsKey("SpeedCeiling")) {
            throw "DualBench selects a dedicated three-second, 96-count build"
        }
        $name = "dual_wheel_bench_96"
        $defines = @("-DDUAL_BENCH", "-DSTOP_LOG", "-DSPEED_CEILING=112")
    }
    if ($VerifyDrive) {
        if ($Diagnostic -or $HallOnly -or $Speed20 -or $PSBoundParameters.ContainsKey("SpeedCeiling")) {
            throw "VerifyDrive selects the 96/112 comparison and must be used alone"
        }
        $Speed20 = $true
        $SpeedCeiling = 112
    }
    if ($SpeedCeiling -ne 80 -and !$Speed20) { throw "SpeedCeiling requires Speed20" }
    if ($Diagnostic) { $name = "left_wheel_diag"; $defines = @("-DSTOP_LOG") }
    if ($Speed20) {
        if ($Diagnostic -or $HallOnly) { throw "Choose one firmware variant" }
        $name = "left_wheel_speed_20s"
        $defines = @("-DSTOP_LOG", "-DSPEED_TEST_20S", "-DSPEED_CEILING=$SpeedCeiling")
        if ($SpeedCeiling -ne 80) {
            $name = "left_wheel_speed_20s_$SpeedCeiling"
        }
        if ($VerifyDrive) {
            $name = "left_wheel_verify_96_112"
            $defines += "-DVERIFY_DRIVE"
        }
    }
    if ($HallOnly) {
        if ($Diagnostic) { throw "Choose one firmware variant" }
        $name = "left_hall_check"
        $source = "hall_check.c"
    }
    & "$ToolDir/arm-none-eabi-gcc.exe" @defines -std=c11 -mcpu=cortex-m3 -mthumb -Os -Wall -Wextra -Werror -ffreestanding -fno-builtin -nostdlib -DSTM32F103xE "-I$CmsisDir/Include" "-I$CmsisDir/Device/ST/STM32F1xx/Include" $source -T firmware.ld "-Wl,--build-id=none" -o "$name.elf"
    if ($LASTEXITCODE) { throw "ARM compilation failed" }
    & "$ToolDir/arm-none-eabi-objcopy.exe" -O binary "$name.elf" "$name.bin"
    if ($LASTEXITCODE) { throw "Binary export failed" }
    Get-FileHash "$name.bin" -Algorithm SHA256
} finally { Pop-Location }

