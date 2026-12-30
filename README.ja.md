# FRDM-MCXW72 openvela ポート

[English](README.md) | [简体中文](README.zh-CN.md) | **日本語**

**NXP FRDM-MCXW72** 開発ボード（**MCXW727CMFTBT**、Arm Cortex-M33 @ 96 MHz、2 MiB CM33_0 Flash、232 KiB 構成済みアプリ STCM SRAM、8 MiB 外部 SPI NOR Flash、`FXLS8964AF` 加速度・温度センサ、`ALS-PT19` 照度センサ、`TPM0` 3ch RGB PWM、`FlexCAN0` Classic CAN + ISO CAN-FD/BRS・**`J21`** 端子、`WDOG0` ウォッチドッグ、`LPTMR0` + `LPIT0` タイマ、`RTC` 32.768 kHz 時計・アラーム（VBAT リセット保持）、`LPUART0` 第 2 UART、`CRC0` ハードウェア CRC エンジン）向けの完全アウトオブツリー Apache NuttX / **openvela** BSP です。

openvela の `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` により `vendor/nxp/` 配下へ実装しており、上流 `nuttx/`・`apps/` への変更は **0 件**、工場出荷 NBU 無線ファームウェア（`0x48800000`）および `WDOG1` へのアクセスも **0 件** です。

## 開発進捗・検証マトリクス

| フェーズ | 対象範囲 | Renode 検証 | 実機 (FRDM-MCXW72) | 状態 |
|---|---|---:|---:|---|
| **Phase 0** | 最小シャロークローン環境構築（~600 MB）、macOS CMake+Ninja、NBU 保護付き書き込みスクリプト | — | 検証済 | ✅ 完了 |
| **Phase 1** | `SCG0` 96 MHz FIRC、`MRCC0`、`WDOG0` 初期無効化、NXP ROM ベクタテーブル、外部 IRQ 78 本、SysTick、`LPUART1` NSH（`nsh`） | `7/7` | 検証済 | ✅ 完了 |
| **Phase 2A** | `PORT`（`ALT1` GPIO）+ `RGPIO`（`/dev/userleds`、`/dev/buttons` エッジ割込）、`LPSPI1` + `MX25R6435F`（`/dev/mtd0`）+ 安全 LittleFS `/data` | `14/14` | 検証済 | ✅ 完了 |
| **Phase 2B** | `LPI2C1` 100 kHz（`/dev/i2c1`）+ `FXLS8964AF`（`/dev/uorb/sensor_accel0`）、校正済 `LPADC0` + `VREF0` `ALS-PT19`（`/dev/uorb/sensor_light0`）（`sensor`） | *（上記に含む）* | 検証済 | ✅ 完了 |
| **Phase 3** | `FlexCAN0` Classic CAN 2.0A/B SocketCAN（`can0`、500 kbps、標準/拡張/RTR + 500 ms RTR 自動回収 + TX バックプレッシャ + `ifdown` 原子ロールバック）+ `LPTMR0` 32.768 kHz（`/dev/timer0`） | `24/24` | 検証済 | ✅ 完了 |
| **Phase 4** | **4A.1** FlexCAN0 強制 DOWN キャリア通知 & 4 段階ビットレート ioctl（`canctl`）、**4B.1** `TPM0` RGB PWM（`/dev/pwm0`、D13 排他/D14 分離、`pwmctl`）、**4A.2** ISO CAN-FD 64B + BRS（`canfd` 構成、`7 x 72B` MB）、**4B.2** `WDOG0` ウォッチドッグ（`/dev/watchdog0`、`wdogctl`） | `29/29`（`20` + `9`） | 検証済 | ✅ 完了 |
| **Phase 5** | 残りの CM33_0 安全周辺機能：`RTC` 32.768 kHz（`/dev/rtc0`、IRQ 32 アラーム & VBAT リセット保持）、`LPUART0`（`/dev/ttyS1`、`PTA16/17 ALT6`、`termios`）、`LPIT0` 48 MHz（`/dev/timer1`、IRQ 36）、`CRC0` ハードウェア CRC-32/16 エンジン（`p5ctl`） | `10/10`（×3） | `18/18`* | ✅ 完了 |
| **合計** | **全 CM33_0 安全ボード周辺機能（4 構成：`nsh`, `sensor`, `full`, `canfd`）** | **`84/84`** | **`18/18` + `canfd`** | ✅ 全完了 |

> \* 実機検証（`18/18 PASS` + `canfd` 実機検証 + `SYSRESETREQ`/再書込跨ぎ RTC 保持、詳細は [docs/HARDWARE_VERIFICATION.md](docs/HARDWARE_VERIFICATION.md)）では `/dev/mtd0` を初期化せず、標準では RTC 時刻・アラームも上書きせず、NBU（`0x48800000`）にも一切触れずに全 CM33_0 周辺機能を確認済みです。物理外部 CAN/CAN-FD バス送受信には **`J21`**（`CANH`/`CANL`）への外部ノード接続が必要であり、Renode の外部ピア検証 6 スイート（**`84/84 PASS`**）で決定的に検証しています。

## クイックスタート

```bash
# 1. openvela 最小コア取得と Python venv 構築 (~600 MB)
./scripts/setup_openvela.sh

# 2. 任意の構成をビルド (nsh / sensor / full / canfd)
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build
./scripts/build_mcxw72.sh canfd build

# 3. Renode による実機不要エンドツーエンド検証 (全 6 スイート・84 項目)
for ph in 1 2 3 4 4_canfd 5; do
  HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 "renode/verify_openvela_phase${ph}.py"
done

# 4a. MCU-Link CMSIS-DAP + ROM ISP (`blhost`; 0x48800000 の NBU 保護) による安全書き込み
./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 4b. J-Link MCU-Link OB 利用時は SWD `MCXW727C_M33_0` へ `loadbin` + `verifybin @ 0x00000000`
#     詳細は docs/HARDWARE_VERIFICATION.md または `--enable-hardware` 付 MCP `jlink_safe_flash` を参照。

# 5. MCU-Link VCOM 経由の非破壊実機検証 (18 項目)
.venv/bin/python scripts/verify_hardware_mcxw72.py
```

## NSH 診断コマンド

- `canctl` — `get`、`set <kbps> <sp> [data_kbps data_sp]`、`loopback <0|1>`、`fdtest <peer|loopback>`
- `pwmctl` — `test`、`race`、`ramp <freq> <steps> <delay_ms>`、`set <freq> <r> <g> <b>`、`stop`
- `wdogctl` — `status`、`test <timeout_ms> <pings> <interval_ms>`、`expire <timeout_ms>`
- `p5ctl` — `rtc get|set <epoch>|alarm <rel_secs>`、`crc test`、`uart1 <peer|loopback>`、`timers`

## 書き込み・ストレージ安全規約

- **CM33_0 Flash 範囲**: `0x00000000..0x001FFFFF`（2 MiB）。全消去（mass-erase）、`0x48800000` の工場出荷 NBU 無線ファームウェア、および `WDOG1`（`0x4001B000`）への操作は**厳禁**です。
- **LittleFS 非破壊マウント**: 起動時の `frdm_mcxw72_bringup()` は `/dev/mtd0` を自動フォーマットしません。
- **⚠️ 破壊的操作の注意**: `mount -t littlefs -o forceformat /dev/mtd0 /data` は 8 MiB 外部 SPI NOR Flash の既存データを**完全に消去**します。

## エージェント Skill & MCP サーバ

- **再利用可能 Skill**: [.agents/skills/frdm-mcxw72-openvela/SKILL.md](.agents/skills/frdm-mcxw72-openvela/SKILL.md)
- **安全ガード付き MCP サーバ (`frdm-mcxw72`)**: [tools/frdm_mcxw72_mcp/README.md](tools/frdm_mcxw72_mcp/README.md) — 標準ライブラリのみの Python 3 stdio JSON-RPC 2.0 サーバ（`17/17` ホスト単体テスト合格）。

## ディレクトリ構成

- `vendor/nxp/chips/mcxw72/` — MCXW727C チップドライバ（ROM ベクタ、クロック、IRQ、SysTick、`LPUART0/1`、`RGPIO`、`LPSPI1`、`LPI2C1`、`LPADC0`、`FlexCAN0` Classic/CAN-FD、`LPTMR0`、`LPIT0`、`TPM0`、`WDOG0`、`RTC`、`CRC0`）。
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 ボード設定（`nsh`、`sensor`、`full`、`canfd`）、リンカスクリプト、起動処理、uORB センサドライバ、NSH ツール（`canctl`、`pwmctl`、`wdogctl`、`p5ctl`）。
- `renode/` — Renode プラットフォームモデルおよび 6 スイート自動回帰テスト（`84/84` 項目）。
- `scripts/` — 構築・ビルド・NBU 安全書込・18 項目非破壊実機検証スクリプト。
- `tools/frdm_mcxw72_mcp/` — MCP サーバおよび単体テスト。
- `.agents/skills/frdm-mcxw72-openvela/` — ボード／実機デバッグ用 Agent Skill。
- `docs/` — 再現可能な実機検証記録および Phase 4 計画。
