# FRDM-MCXW72 openvela 适配工程

[English](README.md) | **简体中文** | [日本語](README.ja.md)

面向 **NXP FRDM-MCXW72** 开发板（**MCXW727CMFTBT**，Arm Cortex-M33 @ 96 MHz，2 MiB CM33 Flash，232 KiB 配置应用 STCM SRAM，8 MiB 外置 SPI NOR Flash，`FXLS8964AF` 三轴加速度/温度传感器，`ALS-PT19` 环境光传感器，Rev C/D 原理图搭载 `TJA1462AT` CAN-FD 收发器［UM12222 标注 `TJA1057GTK/3Z`］并引出至 **`J21`**，`LPTMR0` 32.768 kHz 定时器）的 Apache NuttX / **openvela** 芯片与板级支持包（BSP）。

完全采用 openvela 的 `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` 树外（out-of-tree）架构，所有适配代码均位于 `vendor/nxp/` 下——对上游 `nuttx/` 与 `apps/` **零修改**。

## 适配进度与验证状态

| 阶段 | 适配范围 | Renode 仿真 | 物理实机 | 状态 |
|---|---|---:|---:|---|
| **Phase 0** | 最小浅克隆 openvela 引导（~600 MB）、macOS CMake+Ninja 工具链、保护 NBU 的安全烧录脚本 | — | 已验证 | ✅ 完成 |
| **Phase 1** | `SCG0` 96 MHz FIRC、`MRCC0`、`WDOG0`、NXP ROM 启动向量表、78 路外部中断、SysTick、`LPUART1` NSH（`nsh`） | `7/7` | 已验证 | ✅ 完成 |
| **Phase 2A** | `PORT`（`ALT1` GPIO）+ `RGPIO`（`/dev/userleds`、`/dev/buttons` 边沿中断）、`LPSPI1` + `MX25R6435F`（`/dev/mtd0`）+ 安全 LittleFS `/data` | `14/14` | 已验证 | ✅ 完成 |
| **Phase 2B** | `LPI2C1` 100 kHz（`/dev/i2c1`）+ `FXLS8964AF`（`/dev/uorb/sensor_accel0`）、校准版 `LPADC0` + `VREF0` `ALS-PT19`（`/dev/uorb/sensor_light0`）（`sensor`） | *（含于上行）* | 已验证 | ✅ 完成 |
| **Phase 3** | `FlexCAN0` 经典 CAN 2.0A/B SocketCAN（`can0`，500 kbps，标准/扩展/RTR 帧 + 500 ms RTR 超时回收 + TX 背压 + `ifdown` 原子回滚）+ `LPTMR0` 32.768 kHz（`/dev/timer0`）（`full`） | `24/24` | `11/11`* | ✅ 完成（Astra `PASS`） |
| **Phase 4** | 生产级增强与外设扩展（**4A.1** FlexCAN0 R5-01 与波特率 ioctl → **4B.1** `TPM0` RGB PWM → **4A.2** CAN-FD/BRS → **4B.2** `WDOG0` `/dev/watchdog0`，详见 [docs/PHASE4_PLAN.md](docs/PHASE4_PLAN.md)） | 规划中 | 规划中 | 🚧 进行中 |

> \* 物理 FRDM-MCXW72 实机验证（`11/11 PASS`，详见 [docs/HARDWARE_VERIFICATION.md](docs/HARDWARE_VERIFICATION.md)）覆盖启动/NSH、`WDOG0` 关停状态下的单调 `/proc/uptime` 稳定性、`/dev/mtd0` 设备节点注册、`LPI2C1` 100 kHz 扫描与 `FXLS8964AF` uORB 加速度/温度、校准后 `LPADC0` `ALS-PT19` uORB 光照、`LPTMR0 /dev/timer0` 中断以及 `FlexCAN0 can0` 控制器 `UP -> DOWN -> UP` 生命周期。物理外部 CAN 总线双向收帧需在 **`J21`**（`CANH`/`CANL`）接入外部 CAN 节点，当前已在 Renode 中通过外部 `CANEchoPeer` 完成确定性全量验证（`24/24 PASS`，三阶段累计 `45/45 PASS`）。

## 快速开始

```bash
# 1. 拉取最小 openvela 核心仓库并初始化 Python 虚拟环境（~600 MB）
./scripts/setup_openvela.sh

# 2. 构建 Phase 1 (nsh)、Phase 2 (sensor) 或 Phase 3 (full)
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build

# 3. 无硬件在 Renode 中运行端到端自动化验证（累计 45/45 项）
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase1.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase2.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase3.py

# 4a. 通过 MCU-Link CMSIS-DAP + ROM ISP（`blhost`，需支持 ISP 模式；保护 0x48800000 NBU 固件）安全烧录
./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 4b. 若板载探针已刷为 J-Link MCU-Link OB，使用 SWD `MCXW727C_M33_0` `loadbin` + `verifybin @ 0x00000000`
#     详见 docs/HARDWARE_VERIFICATION.md 或启用 `--enable-hardware` 后的 `jlink_safe_flash` MCP 工具。

# 5. 通过板载 MCU-Link VCOM 运行无损实机自动化验证（11/11 项）
.venv/bin/python scripts/verify_hardware_mcxw72.py
```

## 烧录与存储安全红线

- **CM33_0 内部 Flash 边界**：`0x00000000..0x001FFFFF`（2 MiB）。**严禁**执行全片擦除（mass-erase）或触碰位于 `0x48800000` 的原厂 NBU 射频核固件。
- **LittleFS 默认安全挂载**：`frdm_mcxw72_bringup()` 默认以非破坏方式挂载 `/dev/mtd0` 至 `/data`，绝不在开机时自动格式化空白 Flash。
- **⚠️ 破坏性操作警告**：`mount -t littlefs -o forceformat /dev/mtd0 /data` 会**永久擦除** 8 MiB 外置 SPI NOR Flash 现有内容，仅在确认需要初始化空白或可丢弃分区时手动执行：

```text
openvela> mount -t littlefs -o forceformat /dev/mtd0 /data
openvela> echo hello > /data/test.txt
openvela> cat /data/test.txt
```

## 沉淀的 Agent Skill 与 MCP 工具服务

本次从零适配与实机排错总结出的核心经验（NXP ROM 启动向量保留槽、`WDOG0`/`SCG0`、`PORT ALT1`、`LPSPI1` 连续传输收尾、`LPADC0` 校准位、`CCM32K 0x05`、Cortex-M33 残留 FPB 硬件断点清理、`FlexCAN0` SocketCAN 背压与 RTR 所有权）已直接沉淀为标准 Skill 与 MCP 服务：

- **可复用 Agent Skill**：[.agents/skills/frdm-mcxw72-openvela/SKILL.md](.agents/skills/frdm-mcxw72-openvela/SKILL.md)（含实机踩坑手册、硬件引脚与寄存器图、自动化验证指南）。
- **加固型 MCP Server（`frdm-mcxw72`）**：[tools/frdm_mcxw72_mcp/README.md](tools/frdm_mcxw72_mcp/README.md) — 零第三方依赖 Python 3 stdio JSON-RPC 2.0 服务，提供 `repo_status`、`build_firmware`、`run_renode_suite`、`inspect_elf`、`jlink_probe_status`、`jlink_clear_fpb`、`jlink_read_mem`、`jlink_safe_flash`、`hardware_verify` 共 9 个安全工具。

## 目录结构

- `vendor/nxp/chips/mcxw72/` — MCXW727C 芯片级驱动（ROM 向量表、时钟、中断、SysTick、LPUART、RGPIO、LPSPI、LPI2C、LPADC、FlexCAN0、LPTMR0）。
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 板级配置（`nsh`、`sensor`、`full`）、链接脚本、启动初始化与 uORB 传感器驱动。
- `renode/` — 确定性 Renode 平台模型（`NXP_RGPIO`、`NXP_LPTMR`、`NXP_LPSPI`、`MCXW72_FlexCAN`、`FXLS8964AF`、`CANEchoPeer`）与自动化回归脚本。
- `scripts/` — 环境引导、CMake/Ninja 构建包装、保护 NBU 的 `blhost` 烧录脚本及无损实机验证脚本。
- `tools/frdm_mcxw72_mcp/` — 零依赖 MCP 服务器（封装构建、Renode、ELF 查验、安全 J-Link 与实机验证）。
- `.agents/skills/frdm-mcxw72-openvela/` — 面向 AI 编程助手的板级与实机排错 Skill。
- `docs/` — 可复现的物理实机验证记录与 Phase 4 规划文档。
