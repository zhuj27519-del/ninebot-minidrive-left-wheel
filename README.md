# 双轮台架测试

此前已成功驱动双轮。架空两轮后再上电，满足起步条件时会自动驱动约 3 秒。

使用本分支构建时，在 PowerShell 从仓库根目录执行以下命令。先将 `STM32_CMSIS_DIR` 设置为本机的 STM32F1 CMSIS 目录。

```powershell
.\LeftWheelStandalone\build.ps1 -DualBench
```

构建输出位于 `LeftWheelStandalone/dual_wheel_bench_96.bin`。[已验证的同版本固件](firmware/2026-12-11/dual_wheel_bench_96.bin) · [校验值](firmware/2026-12-11/SHA256SUMS.txt) · [项目总览](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/main)
