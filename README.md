# Ninebot Min_Driv V1.B 单左轮台架实验

面向 STM32F103 的单左轮实验固件、霍尔测速和日志读取工具。驱动程序根据三路霍尔信号选择六步换相状态，通过 TIM1 调整三相 PWM。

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
