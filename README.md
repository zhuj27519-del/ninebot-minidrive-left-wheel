# Ninebot Min_Driv V1.B 电机与蓝牙遥控实验

项目从左轮霍尔测速扩展到双轮驱动和 iPhone 蓝牙遥控。STM32F103 根据各轮霍尔信号进行六步换相，TIM1 驱动左轮，TIM8 驱动右轮。

2026-12-11 的进度包含 UART4 实板验证、三秒开机版固件、Jetson 控制程序、iPhone 长按页面，以及约四秒停机的现场问题。[进度与待办](docs/2026-12-11.md) · [固件与校验值](firmware/2026-12-11/) · [手机控制页](https://zhuj27519-del.github.io/ninebot-minidrive-left-wheel/)

## 版本分支

| 分支 | 用途 |
| --- | --- |
| [single-wheel](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/single-wheel) | 原始单左轮固件和测速工具，对应最早公开的提交。 |
| [uart-diagnostics](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/uart-diagnostics) | RX/TX 串口诊断。关闭两轮 PWM。通过 UART4 测试 STM32 与上位机的收发，PC10 为 TX，PC11 为 RX。 |
| [dual-wheel-bench](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/dual-wheel-bench) | 双轮台架测试。此前已成功驱动双轮。架空两轮后再上电，满足起步条件时会自动驱动约 3 秒。 |
| [dual-wheel-ble](https://github.com/zhuj27519-del/ninebot-minidrive-left-wheel/tree/dual-wheel-ble) | iPhone 蓝牙双轮遥控。使用 iPhone 经 Jetson 控制双轮。按住前进、松手停止驱动。现场长按约 4 秒后停机的问题仍待复测。 |

`main` 汇总源码、固件和实测进度。`gh-pages` 用于发布手机控制页。

## 工程

- `LeftWheelStandalone/` 是独立固件。20 秒测速版在冷上电约 10 秒后自动启动左轮，试转前需固定台架并架空车轮。112 码版已有完整运行记录。96/112 码分档验证版处于待编译和实测阶段。
- `LeftMotor2/` 是早期的镜像修改与回放实验。使用者需自行提供对应版本的原始镜像，构建器会核对 SHA-256。仿真依赖 Python 和 Unicorn 2.x。

## 构建与离线读取

在 Windows PowerShell 中，使用 GNU Arm Embedded 工具链和含有 `Include`、`Device/ST/STM32F1xx/Include` 的 CMSIS 目录。将示例路径换成本机实际路径。

```powershell
.\LeftWheelStandalone\build.ps1 -Speed20 -SpeedCeiling 112 -ToolDir 'C:\Toolchains\arm\bin' -CmsisDir 'C:\SDK\Drivers\CMSIS'
python .\LeftWheelStandalone\read_speed.py .\run_log.bin
```

`run_log.bin` 是从控制板地址 `0x0803E000` 回读的 2048 字节日志页。构建独立分档验证版用 `-VerifyDrive` 替换 `-Speed20 -SpeedCeiling 112`，其 V4 记录使用 `read_verify.py`。输出的速度单位为电频率 Hz，换算机械转速需要电机极对数。独立固件的电流采样极性、量程与采样时刻仍待实测标定。
