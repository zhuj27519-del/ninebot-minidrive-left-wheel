# RX/TX 串口诊断

关闭两轮 PWM。通过 UART4 测试 STM32 与上位机的收发，PC10 为 TX，PC11 为 RX。

使用本分支构建时，在 PowerShell 从仓库根目录执行以下命令。先将 `STM32_CMSIS_DIR` 设置为本机的 STM32F1 CMSIS 目录。

```powershell
.\LeftWheelStandalone\build.ps1 -UartDiag
```

构建输出位于 `LeftWheelStandalone/uart_diag.bin`。[已验证的同版本固件](firmware/2026-12-11/uart_diag.bin) · [校验值](firmware/2026-12-11/SHA256SUMS.txt) · [项目总览](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/main)
