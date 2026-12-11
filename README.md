# iPhone 蓝牙双轮遥控

使用 iPhone 经 Jetson 控制双轮。按住前进、松手停止驱动。现场长按约 4 秒后停机的问题仍待复测。

使用本分支构建时，在 PowerShell 从仓库根目录执行以下命令。先将 `STM32_CMSIS_DIR` 设置为本机的 STM32F1 CMSIS 目录。

```powershell
.\LeftWheelStandalone\build.ps1 -RemoteControl
```

构建输出位于 `LeftWheelStandalone/dual_wheel_uart4_hold_96.bin`。[已验证的同版本固件](firmware/2026-12-11/dual_wheel_uart4_hold_96.bin) · [校验值](firmware/2026-12-11/SHA256SUMS.txt) · [项目总览](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/main)
