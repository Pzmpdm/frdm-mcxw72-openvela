# FRDM-MCXW72 openvela ポート

[English](README.md) | [简体中文](README.zh-CN.md) | **日本語**

**NXP FRDM-MCXW72** 開発ボード（**MCXW727CMFTBT**、Arm Cortex-M33 @ 96 MHz、2 MiB CM33 Flash、232 KiB 構成済みアプリ STCM SRAM、8 MiB 外部 SPI NOR Flash、`FXLS8964AF` 加速度・温度センサ、`ALS-PT19` 照度センサ、Rev C/D 回路図上の CAN-FD トランシーバ `TJA1462AT`［UM12222 表記は `TJA1057GTK/3Z`］・**`J21`** 端子、`LPTMR0` 32.768 kHz タイマ）向けの Apache NuttX / **openvela** チップ・ボードサポートパッケージ（BSP）です。

openvela の `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` により `vendor/nxp/` 配下へ完全にアウトオブツリー実装しており、上流 `nuttx/` および `apps/` への変更は **0 件** です。

## 開発進捗・検証状況

| フェーズ | 対象範囲 | Renode 検証 | 実機 (FRDM-MCXW72) | 状態 |
|---|---|---:|---:|---|
| **Phase 0** | 最小シャロークローン環境構築（~600 MB）、macOS CMake+Ninja、NBU 保護付き書き込みスクリプト | — | 検証済 | ✅ 完了 |
| **Phase 1** | `SCG0` 96 MHz FIRC、`MRCC0`、`WDOG0`、NXP ROM ベクタテーブル、外部 IRQ 78 本、SysTick、`LPUART1` NSH（`nsh`） | `7/7` | 検証済 | ✅ 完了 |
| **Phase 2A** | `PORT`（`ALT1` GPIO）+ `RGPIO`（`/dev/userleds`、`/dev/buttons` エッジ割込）、`LPSPI1` + `MX25R6435F`（`/dev/mtd0`）+ 安全 LittleFS `/data` | `14/14` | 検証済 | ✅ 完了 |
| **Phase 2B** | `LPI2C1` 100 kHz（`/dev/i2c1`）+ `FXLS8964AF`（`/dev/uorb/sensor_accel0`）、校正済 `LPADC0` + `VREF0` `ALS-PT19`（`/dev/uorb/sensor_light0`）（`sensor`） | *（上記に含む）* | 検証済 | ✅ 完了 |
| **Phase 3** | `FlexCAN0` Classic CAN 2.0A/B SocketCAN（`can0`、500 kbps、標準/拡張/RTR + 500 ms RTR 自動回収 + TX バックプレッシャ + `ifdown` 原子ロールバック）+ `LPTMR0` 32.768 kHz（`/dev/timer0`）（`full`） | `24/24` | `11/11`* | ✅ 完了（Astra `PASS`） |
| **Phase 4** | 本番品質強化と周辺機能拡張（**4A.1** FlexCAN0 R5-01 & ビットレート ioctl → **4B.1** `TPM0` RGB PWM → **4A.2** CAN-FD/BRS → **4B.2** `WDOG0` `/dev/watchdog0`、詳細は [docs/PHASE4_PLAN.md](docs/PHASE4_PLAN.md)） | 計画中 | 計画中 | 🚧 進行中 |

> \* 実機検証（`11/11 PASS`、詳細は [docs/HARDWARE_VERIFICATION.md](docs/HARDWARE_VERIFICATION.md)）では起動・NSH、`WDOG0` 無効時の単調 `/proc/uptime` 安定性、`/dev/mtd0` デバイス登録、`LPI2C1` 100 kHz スキャンと `FXLS8964AF` uORB 加速度/温度、校正済 `LPADC0` `ALS-PT19` uORB 照度、`LPTMR0 /dev/timer0` 割込、および `FlexCAN0 can0` の `UP -> DOWN -> UP` ライフサイクルを確認済みです。外部ノードとの物理 CAN バス双方向フレーム送受信は **`J21`**（`CANH`/`CANL`）への外部 CAN 接続が必要であり、Renode の外部 `CANEchoPeer` で決定的に検証しています（`24/24 PASS`、全 3 フェーズ計 `45/45 PASS`）。

## クイックスタート

```bash
# 1. openvela 最小コア取得と Python venv 構築 (~600 MB)
./scripts/setup_openvela.sh

# 2. Phase 1 (nsh) / Phase 2 (sensor) / Phase 3 (full) をビルド
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build

# 3. Renode による実機不要エンドツーエンド検証 (全 45 項目)
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase1.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase2.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase3.py

# 4a. MCU-Link CMSIS-DAP + ROM ISP (`blhost`、ISP 進入必須；0x48800000 の NBU 保護) による安全書き込み
./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 4b. J-Link MCU-Link OB 利用時は SWD `MCXW727C_M33_0` へ `loadbin` + `verifybin @ 0x00000000`
#     詳細は docs/HARDWARE_VERIFICATION.md または `--enable-hardware` 付 MCP `jlink_safe_flash` を参照。

# 5. MCU-Link VCOM 経由の非破壊実機検証 (11 項目)
.venv/bin/python scripts/verify_hardware_mcxw72.py
```

## 書き込み・ストレージ安全規約

- **CM33_0 Flash 範囲**: `0x00000000..0x001FFFFF`（2 MiB）。全消去（mass-erase）や `0x48800000` の工場出荷 NBU 無線ファームウェアへの操作は**厳禁**です。
- **LittleFS 非破壊マウント**: 起動時の `frdm_mcxw72_bringup()` は `/dev/mtd0` を自動フォーマットしません。
- **⚠️ 破壊的操作の注意**: `mount -t littlefs -o forceformat /dev/mtd0 /data` は 8 MiB 外部 SPI NOR Flash の既存データを**完全に消去**します。空または初期化可能なフラッシュでのみ明示実行してください：

```text
openvela> mount -t littlefs -o forceformat /dev/mtd0 /data
openvela> echo hello > /data/test.txt
openvela> cat /data/test.txt
```

## エージェント Skill & MCP サーバ

実機デバッグ知見（NXP ROM ベクタ、`WDOG0`/`SCG0`、`PORT ALT1`、`LPSPI1` `CONT` 終端、`LPADC0` 校正、`CCM32K 0x05`、Cortex-M33 残留 FPB ブレークポイント復旧、`FlexCAN0` SocketCAN バックプレッシャ・RTR 回収）をリポジトリ内に標準化しています：

- **再利用可能 Skill**: [.agents/skills/frdm-mcxw72-openvela/SKILL.md](.agents/skills/frdm-mcxw72-openvela/SKILL.md)
- **安全ガード付き MCP サーバ (`frdm-mcxw72`)**: [tools/frdm_mcxw72_mcp/README.md](tools/frdm_mcxw72_mcp/README.md) — 標準ライブラリのみの Python 3 stdio JSON-RPC 2.0 サーバ（`repo_status`、`build_firmware`、`run_renode_suite`、`inspect_elf`、`jlink_probe_status`、`jlink_clear_fpb`、`jlink_read_mem`、`jlink_safe_flash`、`hardware_verify`）。

## ディレクトリ構成

- `vendor/nxp/chips/mcxw72/` — MCXW727C チップドライバ（ROM ベクタ、クロック、IRQ、SysTick、LPUART、RGPIO、LPSPI、LPI2C、LPADC、FlexCAN0、LPTMR0）。
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 ボード設定（`nsh`、`sensor`、`full`）、リンカスクリプト、起動処理、uORB センサ下位ドライバ。
- `renode/` — Renode プラットフォームモデルおよび自動回帰テスト。
- `scripts/` — 構築・ビルド・NBU 安全書込・非破壊実機検証スクリプト。
- `tools/frdm_mcxw72_mcp/` — ビルド・Renode・ELF 解析・安全 J-Link・実機検証を統合した MCP サーバ。
- `.agents/skills/frdm-mcxw72-openvela/` — ボード／実機デバッグ用 Agent Skill。
- `docs/` — 再現可能な実機検証記録および Phase 4 計画。
