# FRDM-MCXW72 openvela 适配工程

[English](README.md) | **简体中文** | [日本語](README.ja.md)

面向 **NXP FRDM-MCXW72** 开发板（**MCXW727CMFTBT**，Arm Cortex-M33 @ 96 MHz，2 MiB CM33_0 Flash，232 KiB 配置应用 STCM SRAM，8 MiB 外置 SPI NOR Flash，`FXLS8964AF` 三轴加速度/温度传感器，`ALS-PT19` 环境光传感器，`TPM0` 三路 RGB PWM，`FlexCAN0` 经典 CAN + ISO CAN-FD/BRS 并引出至 **`J21`**，`WDOG0` 硬件看门狗，`LPTMR0` + `LPIT0` 双独立硬件定时器，`RTC` 32.768 kHz 实时时钟/闹钟及 VBAT 复位保持，`LPUART0` 第二串口，`CRC0` 硬件校验引擎）的完整树外 Apache NuttX / **openvela** 芯片与板级支持包（BSP）。

完全采用 openvela 的 `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` 树外（out-of-tree）架构，所有适配代码均位于 `vendor/nxp/` 下——对上游 `nuttx/` 与 `apps/` **零修改**，且**严禁触碰**原厂 NBU 射频固件（`0x48800000`）与 `WDOG1`。

## 全量适配进度与验证矩阵

| 阶段 | 适配范围 | Renode 仿真 | 物理实机 | 状态 |
|---|---|---:|---:|---|
| **Phase 0** | 最小浅克隆 openvela 引导（~600 MB）、macOS CMake+Ninja 工具链、保护 NBU 的安全烧录脚本 | — | 已验证 | ✅ 完成 |
| **Phase 1** | `SCG0` 96 MHz FIRC、`MRCC0`、`WDOG0` 早期关停、NXP ROM 启动向量表、78 路外部中断、SysTick、`LPUART1` NSH（`nsh`） | `7/7` | 已验证 | ✅ 完成 |
| **Phase 2A** | `PORT`（`ALT1` GPIO）+ `RGPIO`（`/dev/userleds`、`/dev/buttons` 边沿中断）、`LPSPI1` + `MX25R6435F`（`/dev/mtd0`）+ 安全 LittleFS `/data` | `14/14` | 已验证 | ✅ 完成 |
| **Phase 2B** | `LPI2C1` 100 kHz（`/dev/i2c1`）+ `FXLS8964AF`（`/dev/uorb/sensor_accel0`）、校准版 `LPADC0` + `VREF0` `ALS-PT19`（`/dev/uorb/sensor_light0`）（`sensor`） | *（含于上行）* | 已验证 | ✅ 完成 |
| **Phase 3** | `FlexCAN0` 经典 CAN 2.0A/B SocketCAN（`can0`，500 kbps，标准/扩展/RTR 帧 + 500 ms RTR 超时回收 + TX 背压 + `ifdown` 原子回滚）+ `LPTMR0` 32.768 kHz（`/dev/timer0`） | `24/24` | 已验证 | ✅ 完成 |
| **Phase 4** | **4A.1** FlexCAN0 强制 DOWN 载波通知与 4 档波特率 ioctl（`canctl`）、**4B.1** `TPM0` 三路 RGB PWM（`/dev/pwm0`，D13 独占/D14 隔离，`pwmctl`）、**4A.2** ISO CAN-FD 64B + BRS（`canfd` 配置，`7 x 72B` MB）、**4B.2** `WDOG0` 硬件看门狗（`/dev/watchdog0`，`wdogctl`） | `29/29`（`20` + `9`） | 已验证 | ✅ 完成 |
| **Phase 5** | 其余全部 CM33_0 安全外设：`RTC` 32.768 kHz（`/dev/rtc0`，IRQ 32 闹钟与 VBAT 跨复位保持）、`LPUART0`（`/dev/ttyS1`，`PTA16/17 ALT6`，POSIX `termios`）、`LPIT0` 48 MHz（`/dev/timer1`，IRQ 36）、`CRC0` 硬件 CRC-32/CRC-16 引擎（`p5ctl`） | `10/10`（×3） | `18/18`* | ✅ 完成 |
| **总计** | **全部 CM33_0 安全板级外设（4 套配置：`nsh`、`sensor`、`full`、`canfd`）** | **`84/84`** | **`18/18` + `canfd`** | ✅ 全部完成 |

> \* 物理 FRDM-MCXW72 实机验证（`18/18 PASS` + `canfd` 实机验证 + 跨 `SYSRESETREQ` 与重刷的 RTC 真机保持，详见 [docs/HARDWARE_VERIFICATION.md](docs/HARDWARE_VERIFICATION.md)）以完全无损方式覆盖全部已适配 CM33_0 外设（绝不格式化 `/dev/mtd0`，默认保留 RTC 时间与闹钟，绝不触碰 NBU `0x48800000`）。物理外部 CAN/CAN-FD 总线双向帧交互需在 **`J21`**（`CANH`/`CANL`）接入外部 CAN 节点，当前已在 Renode 6 套确定性套件中通过外部对端完成全量验证（**`84/84 PASS`**）。

## 快速开始

```bash
# 1. 拉取最小 openvela 核心仓库并初始化 Python 虚拟环境（~600 MB）
./scripts/setup_openvela.sh

# 2. 构建任意配置：nsh、sensor、full（经典 CAN + 全外设）或 canfd（ISO CAN-FD + 全外设）
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build
./scripts/build_mcxw72.sh canfd build

# 3. 无硬件在 Renode 中运行全部 6 套端到端自动化验证（84/84 项）
for ph in 1 2 3 4 4_canfd 5; do
  HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 "renode/verify_openvela_phase${ph}.py"
done

# 4a. 通过 MCU-Link CMSIS-DAP + ROM ISP（`blhost`；保护 0x48800000 NBU 固件）安全烧录
./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 4b. 若板载探针为 J-Link MCU-Link OB，使用 SWD `MCXW727C_M33_0` `loadbin` + `verifybin @ 0x00000000`
#     详见 docs/HARDWARE_VERIFICATION.md 或启用 `--enable-hardware` 后的 `jlink_safe_flash` MCP 工具。

# 5. 通过板载 MCU-Link VCOM 运行无损实机自动化验证（18/18 项）
.venv/bin/python scripts/verify_hardware_mcxw72.py
```

## 内置 NSH 诊断与控制工具

- `canctl` — `get`、`set <kbps> <sp> [data_kbps data_sp]`、`loopback <0|1>`、`fdtest <peer|loopback>`
- `pwmctl` — `test`、`race`、`ramp <freq> <steps> <delay_ms>`、`set <freq> <r> <g> <b>`、`stop`
- `wdogctl` — `status`、`test <timeout_ms> <pings> <interval_ms>`、`expire <timeout_ms>`
- `p5ctl` — `rtc get|set <epoch>|alarm <rel_secs>`、`crc test`、`uart1 <peer|loopback>`、`timers`

## 烧录与存储安全红线

- **CM33_0 内部 Flash 边界**：`0x00000000..0x001FFFFF`（2 MiB）。**严禁**执行全片擦除（mass-erase）或触碰位于 `0x48800000` 的原厂 NBU 射频核固件及 `WDOG1`（`0x4001B000`）。
- **LittleFS 默认安全挂载**：`frdm_mcxw72_bringup()` 默认以非破坏方式挂载 `/dev/mtd0` 至 `/data`，绝不在开机时自动格式化空白 Flash。
- **⚠️ 破坏性操作警告**：`mount -t littlefs -o forceformat /dev/mtd0 /data` 会**永久擦除** 8 MiB 外置 SPI NOR Flash 现有内容，仅在确认需要初始化空白或可丢弃分区时手动执行。

## 沉淀的 Agent Skill 与 MCP 工具服务

从零适配与实机排错总结出的核心经验与安全工具链已直接沉淀在仓库内：

- **可复用 Agent Skill**：[.agents/skills/frdm-mcxw72-openvela/SKILL.md](.agents/skills/frdm-mcxw72-openvela/SKILL.md)（含实机踩坑手册、硬件引脚与寄存器图、自动化验证指南）。
- **加固型 MCP Server（`frdm-mcxw72`）**：[tools/frdm_mcxw72_mcp/README.md](tools/frdm_mcxw72_mcp/README.md) — 零第三方依赖 Python 3 stdio JSON-RPC 2.0 服务（`16/16` 主机单元测试，覆盖 MCP 与 RTC 恢复安全），提供 `repo_status`、`build_firmware`、`run_renode_suite`、`inspect_elf`、`jlink_probe_status`、`jlink_clear_fpb`、`jlink_read_mem`、`jlink_safe_flash`、`hardware_verify` 共 9 个安全工具。

## 目录结构

- `vendor/nxp/chips/mcxw72/` — MCXW727C 芯片级驱动（ROM 向量表、时钟、中断、SysTick、`LPUART0/1`、`RGPIO`、`LPSPI1`、`LPI2C1`、`LPADC0`、`FlexCAN0` 经典/CAN-FD、`LPTMR0`、`LPIT0`、`TPM0`、`WDOG0`、`RTC`、`CRC0`）。
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 板级配置（`nsh`、`sensor`、`full`、`canfd`）、链接脚本、启动初始化、uORB 传感器驱动及树外 NSH 工具（`canctl`、`pwmctl`、`wdogctl`、`p5ctl`）。
- `renode/` — 确定性 Renode 平台模型（`NXP_RGPIO`、`NXP_LPTMR`、`NXP_LPSPI`、`MCXW72_FlexCAN`、`NXP_TPM`、`NXP_WDOG32`、`NXP_RTC`、`NXP_CRC`、`FXLS8964AF`、`CANEchoPeer`、`UARTEchoPeer`）与 6 套自动化回归脚本（`84/84` 项）。
- `scripts/` — 环境引导、CMake/Ninja 构建包装、保护 NBU 的 `blhost` 烧录脚本及 18 项无损实机验证脚本。
- `tools/frdm_mcxw72_mcp/` — 零依赖 MCP 服务器与主机单元测试。
- `.agents/skills/frdm-mcxw72-openvela/` — 面向 AI 编程助手的板级与实机排错 Skill。
- `docs/` — 可复现的物理实机验证记录与 Phase 4 规划文档。
