<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# OPPO Pad 4 Pro（OPD2409）运行原生 macOS

**OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`）独立适配分支**

[![base](https://img.shields.io/badge/base-v0.13.1-orange)](CHANGELOG.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3%20(26C62)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[重要声明](#重要声明不与一加平板-2-pro-通用) · [与原版对比](#与原版-v0100-的关键差异) · [改动明细](#本项目具体改动明细按模块划分) · [实机验证](#实机验证状态) · [构建与安装](#构建与安装) · [审计文档](#审计与移植文档) · [English](README.en.md)

</div>

> **预览版与数据警示**：安装会重新分区并**清除平板上的全部用户数据**（Android、Linux、macOS），请务必在操作前完成个人数据及原厂关键分区冷备份（详见 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)），并阅读文末的[免责声明](#免责声明)。

## 重要声明：不与一加平板 2 Pro 通用

本项目基于上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) **`v0.13.1`（commit `9cf8c02`）** 独立开发，面向 **OPPO Pad 4 Pro（国行 `OPD2409` / `OP615CL1`，Project ID `24924`）**，**与一加平板 2 Pro（`OPD2413`，Project ID `24926` / `24976`）不通用**：

- **UFS 分区几何不同**：OPD2409 的 `#14 super` 分区截止于 LBA **`3643623`**、`#15 userdata` 起始于 LBA **`3643624`**（比 OPD2413 的 `3617585` / `3617586` 大约 `101.7 MiB`），512 GB 机型 `android-macos` / `macos` 系统盘精确容量为 **`453474 MiB`**（OPD2413 为 `453578 MiB`）。
- **严格跨机型防护**：直接混刷 OPD2413 与 OPD2409 的安装包会破坏 `super` 尾部导致原厂 Android 无法启动。本仓通过统一板级注册表 [`tools/boards.py`](tools/boards.py) 实现 **`Project ID (24924) ↔ 板级配置 (boards/opd2409) ↔ 14 个受保护分区精确边界`** 三重强绑定，跨机型刷写会被安装器零写入直接拒绝。
- **开机动态内存表（`v0.13.0+`）**：启动固件在每次开机时从 ABL 设备树动态计算物理内存布局，无需构建期连接平板导出 `erhai-memory.json`，同一个 `OPD2409` 安装包同时适配 12 GB 与 16 GB 内存规格（安装前仍会对实时设备树执行只读内存规则校验）。

---

## 实机验证状态

| 验证项目 | 实测结果 |
| --- | --- |
| 实测设备 | OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`，16 GB RAM + 512 GB UFS） |
| 原厂基线系统 | ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`），原厂 ABL（无需降级或替换 `abl_a`） |
| 验证布局 | **`android-macos` 双系统**（`userdata` `16 GiB` + `macos_esp` `1 GiB` + `macos_nvram` `8 MiB` + `macos` `442.86 GiB`） |
| RAM 探针与试跑 | 主线 Linux 7.4.0 RAM installer、本机 `ram-memory.json` 导出、v2 Stage 0 + UEFI 试跑进入 macOS 27.3 桌面与 PMIC SDAM2 守卫归零 `(0,0,0,0)` 全部实机通过 |
| 正式安装与开机 | 10/10 产物 SHA-256 校验、GPT 改写、双系统 `boot_a` 全量 96 MiB 读回校验与 UniXNU 图形菜单冷启动全部通过 |

### 系统能力概览（继承上游 `v0.13.1`）

✅ 支持　🟡 部分支持　❌ 暂不支持

| 状态 | 功能 | 说明 |
| :---: | --- | --- |
| ✅ | 系统与性能 | 原生运行 **macOS 27.3 正式版（`26C62`）**（无虚拟化），骁龙 8 至尊版八核 CPU 全启用、支持系统低电量模式与后台 6 核簇调度，开机动态内存表同时支持 12 GB / 16 GB 机型 |
| ✅ | 显示与触控 | Adreno 830 硬件加速（Turnip 跟进 Mesa 主线、桌面合成提速），13.2 英寸 3392×2400 120 Hz，原生多点触控（`v0.13.1` 触控线程 CPU 占用降四成）、自动亮度独立线程防卡顿与四向旋屏 |
| ✅ | 通信与外设 | Wi-Fi（WCN7860，含 WPA3-SAE、802.11 省电与 AirDrop/AWDL）、蓝牙、六扬声器与双麦、原装键盘盖（含蓝牙分离模式原生触控板与完整 Mac 键位）、主动压感手写笔与 `CPS8601` 磁吸无线笔充 |
| ✅ | 多系统共存 | 支持 `macos`、`android-macos`、`linux-macos`、`android-linux-macos` 四种布局及自定义 `--android-gib`，通过 UniXNU 菜单（标题 `OPPO Pad 4 Pro`）或 `boot-switch` 切换 |
| 🟡 | 睡眠 / 相机 / USB-C | 支持深度睡眠（电源键唤醒）、前置系统摄像头与 ErhaiCamera 拍照、部分 USB-C 外设与 OTG |
| ❌ | 限制项 | 暂不支持外接显示器、系统在线更新、FileVault、x86 应用与依赖 Apple 安全芯片的高级数据保护 |

---

## 与原版 v0.13.1 的关键差异

下表列出本项目与上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) `v0.13.1`（commit `9cf8c02`）在硬件参数、安装机制与工程实现上的核心不同：

| 对比维度 | 原版 `onepluspad-2pro-macos (v0.13.1)` | 本项目 `pad4pro-macos (OPD2409)` |
| --- | --- | --- |
| **目标机型** | 一加平板 2 Pro（`OPD2413` / `erhai`） | **OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`）**（同时保留上游 `erhai` 未破坏） |
| **Project ID 绑定** | 硬编码允许 `24926` / `24976` | 新增板级注册表强隔离：`opd2409` 唯一绑定 **`24924`**，`erhai` 保持 `24926` / `24976` |
| **`#14 super` 结束 LBA** | `3617585` | **`3643623`**（大 26,038 个 4 KiB 扇区，约大 `101.7 MiB`） |
| **`#15 userdata` 起始 LBA** | `3617586` | **`3643624`**（跨机型混刷会直接破坏 `super` 尾部） |
| **512 GB `macos` 系统盘容量** | `macos`/`android-macos`: `453578 MiB`<br>`linux-macos`/`android-linux-macos`: `226273 MiB` | `macos`/`android-macos`: **`453474 MiB`**（少 104 MiB）<br>`linux-macos`/`android-linux-macos`: **`226225 MiB`**（少 48 MiB） |
| **构建与脚本板级配置** | 全仓 20+ 处硬编码 `boards/erhai/board.toml` | 全部解耦为 `--board <id>` / `ERHAI_BOARD`，`--board opd2409` 全链路贯通 |
| **安装包跨机型防混刷** | `install.json` 无 `board` / `project_ids` 字段 | `install.json` 写入 `board` 与 `project_ids`；旧版无 `board` 包默认绑定 `erhai` 并拒绝刷入 OPD2409 |
| **系统与菜单标识** | ADT `product-name` 与 UniXNU 标题为 `OnePlus Pad 2 Pro` | ADT `product-name` 与 UniXNU 启动菜单标题为 **`OPPO Pad 4 Pro`** |
| **ColorOS 17 ABL 试跑** | 直接对 Android v4 `boot-target.img` 执行 `fastboot boot`，在 ColorOS 17 ABL 上报 `Invalid Parameter` 失败 | 自动识别 v4 `Invalid Parameter` 并用同份 `stage0` + `uefi-esp` 生成匹配 Android v2 试跑镜像，完整执行 PMIC SDAM2 `(0,0,0,0)` 启动健康检验 |
| **大分区串口下载稳定性** | 单次连续 `gzip \| base64` 吐出整个 96 MiB 分区，在 Windows `usbser.sys` 下易缓冲溢出丢包 | 升级为 **512 KiB 分片 + 逐片 SHA-256 校验 + 最多 3 次自动重试 + 整包校验** |
| **Windows 检出构建防护** | 无 LF 强制约束，Windows `autocrlf=true` 会导致 RAM installer `init` 含 `CRLF` 触发 `panic=10` | 新增 `.gitattributes` 纯 LF 规则 + `installer-build` LF 规范化与 `runnable()` CRLF 硬拒门禁 |
| **核心内核与驱动** | XNU 27.3 补丁 + SM8750/Adreno 830/WCN7860/触控/音频/电源/手写笔充电/相机原生驱动 | **与上游 `v0.12.2` 保持完全一致**（实机审计确认 15 项板载固件中 13 项字节级一致，I2C 芯片含 `CPS8601 @ 0x41` 全同源） |

---

## 本项目具体改动明细（按模块划分）

基于 `v0.10.0` 共涉及 4 个主题提交，改动按模块清晰隔离，**未修改任何上游驱动逻辑或 `boards/erhai/` 原始配置**：

### 1. 独立板级配置（新增 `boards/opd2409/`）
- [`boards/opd2409/board.toml`](boards/opd2409/board.toml)：独立定义 `[board]`（`id="opd2409"`, `model="OPD2409"`, `device_code="OP615CL1"`, `product_name="OPPO Pad 4 Pro"`）、`[adt.product.string]` 及经实机 Root 6-LUN GPT 字节级核验的 `[installer]` 几何与 14 个受保护分区；硬件参数段与 `erhai` 同步并受离线防漂移测试保护。
- [`boards/opd2409/opd2409.dts`](boards/opd2409/opd2409.dts)、[`boards/opd2409/gop.toml`](boards/opd2409/gop.toml)、[`boards/opd2409/PanelReset.h`](boards/opd2409/PanelReset.h)：独立的设备树入口、GOP 帧缓冲配置与面板复位头文件。

### 2. 板级注册表与防混刷隔离
- **新增 [`tools/boards.py`](tools/boards.py)**：自动发现 `boards/*/` 板级目录，强制校验各板级 `project_ids` 互斥无重叠，提供 `resolve_board()`、`board_for_project_id()` 与 `match_device()`（强制校验 `oplusboot.prjname` + 实时 DT `model`）。
- **改造 [`tools/installer/layout.py`](tools/installer/layout.py)**：移除写死的全局 `CFG` 单板常量，改为按板级动态加载受保护分区、`userdata_first_lba`、`disk_sectors` 与容量计算。
- **改造 [`tools/installer-pack`](tools/installer-pack)**：新增 `--board` 参数，并在生成的 `install.json` 中固化 `board` 与 `project_ids`。
- **改造 [`tools/installer/main.py`](tools/installer/main.py)**：
  - 新增 `--board` 参数；强制校验 `--board`、安装包 `install.json`、实机 `oplusboot.prjname`、`MODEL` 与 14 分区受保护表五方一致；
  - 兼容缺失 `board` 字段的旧版 OPD2413 安装包（默认绑定 `erhai`，连接 OPD2409 时零写入拒绝）。

### 3. 全链路构建、启动菜单与驱动脚本多板级解耦（23 个文件）
- **构建入口与固件工具**：[`tools/build`](tools/build)、[`tools/boot-build-kc.py`](tools/boot-build-kc.py)、[`tools/erhai-memory.py`](tools/erhai-memory.py)、[`tools/fw-prepare-diagnostic.py`](tools/fw-prepare-diagnostic.py)、[`boot/menu/config.py`](boot/menu/config.py)（使 `unixnu.toml` 标题随绑定板级自动生成 `OPPO Pad 4 Pro`）。
- **构建辅助与驱动编译脚本**：`tools/build-support/{audio,desktop,drivers,kernel,rotate,turnip,utilities,volumes,wifi-kexts,wifi}.py`、`image/{build_volumes,root_inputs,seed_settings}.py`、`drivers/{board/erhai/keyboard,soc/audio,soc/audio-output,soc/power,soc/power/pump}/compile.py` 全部改为通过 `tools/boards.py` 解析当前 `ERHAI_BOARD`。

### 4. ColorOS 17 ABL 试跑兼容与跨平台传输加固
- **ColorOS 17 v4 `fastboot boot` 自动回退（[`tools/installer/main.py`](tools/installer/main.py)）**：`verify_boot_target()` 在 `fastboot boot boot-target.img` 触发 ColorOS 17 ABL 的 `Invalid Parameter` 时，自动调用 `tools/boot-hook.py --no-android` 使用同份 `stage0.bin` + `uefi-esp.img` 构建匹配 Android v2 试跑镜像 `boot-v2-trial.img` 完成试跑，并继续严格校验 PMIC SDAM2 `(0,0,0,0)` 健康状态。
- **512 KiB 分片 SHA-256 串口下载（[`tools/installer/transport.py`](tools/installer/transport.py)）**：将 `Serial.download()` 改为在平板 `/run` 压缩后按 512 KiB 分片读取、逐片校验 SHA-256（失败最多重试 3 次）并核对整包 gzip 与外层 SHA-256，消除 Windows `usbser.sys` 接收 96 MiB `boot_a`/`vendor_boot_a` 时的丢包。
- **initramfs 纯 `LF` 防护（[`.gitattributes`](.gitattributes)、[`tools/installer-build`](tools/installer-build)）**：强制文本文件 `eol=lf`，并在打包 initramfs 时标准化脚本行尾且在 `runnable()` 中拒绝任何含 `\r` 的 shebang。

### 5. 离线测试套件与实机审计文档
- **新增 [`tests/installer/test_opd2409_port.py`](tests/installer/test_opd2409_port.py)**（13 项离线测试，全部通过）：覆盖板级互斥、共享硬件段防漂移、菜单标题绑定、initramfs 纯 LF 校验、OPD2409 四种布局与自定义容量、跨机型（OPD2413 ↔ OPD2409）几何与 Project ID 拒绝、旧版包拒绝、序列号不匹配拒绝，以及 ColorOS 17 ABL v2 试跑回退校验。
- **新增 4 份实机移植文档**：[DEVICE_AUDIT.md](DEVICE_AUDIT.md)、[HARDWARE_DIFF.md](HARDWARE_DIFF.md)、[PORTING_PLAN.md](PORTING_PLAN.md)、[RECOVERY_PLAN.md](RECOVERY_PLAN.md)；移除上游赞助收款文件（`SPONSORS.md` 与赞赏/公众号二维码图片）。

### 6. 与原版保持不变的部分
- XNU 27.3 内核源码补丁序列（`kernel/`）、Apple 镜像组装与签名/信任缓存流水线、Turnip/Metal 图形栈、全部 SM8750 与板级硬件驱动源码（GPU、DPU、Wi-Fi、蓝牙、音频、充电、触控、手写笔、键盘盖、传感器、相机、睡眠）、上游 `boards/erhai/` 配置及全部 `pins/*.lock.toml` 锁定依赖均保持与 `v0.10.0` 一致。

---

## 构建与安装

**国行 OPPO Pad 4 Pro（`OPD2409`，Project ID `24924`）请按本节安装。** 本节记录的是 ColorOS 17、16 GB / 512 GB 实机验证过的 `android-macos` 双系统。请使用本仓源码为 `opd2409` 构建，不要下载或刷入一加 `OPD2413` 的安装包，也不要套用其升级或恢复命令。

构建主机需 x86_64 Linux（或 Windows + WSL2 原生 `ext4` 虚拟盘，至少预留 100 GiB 空间与 12 GB+ 内存/Swap），以及你本地从 Apple Developer Downloads 获取的 `Xcode 26.5`、`Xcode 26.1` 与 `KDK 26.5.2 (25F84)`。仅准备 Apple SDK/KDK 时，可参考[上游 SDK 提取说明](docs/BUILD.md#在-linux-上取得-apple-sdk)；设备相关步骤以本节为准。先按 [OPPO 恢复计划](RECOVERY_PLAN.md)备份，再做只读预览。

### 1. 构建 RAM Installer 并零写入提取本机内存表
> **重要**：必须使用 RAM installer 实机导出的内存表作为 `erhai-memory.json`，不可直接拿 Android 下 `/sys/firmware/fdt` 的转换文件替代，否则安装时 `check_memory()` 会因低位保留区差异拒绝写入。

```sh
python3 tools/installer-build --board opd2409 \
  --inputs /path/to/inputs \
  --output /path/to/ram-installer

python3 tools/install inspect --board opd2409 \
  --serial <DEVICE_SERIAL> \
  --installer-image /path/to/ram-installer/installer.img \
  --memory-output /path/to/inputs/erhai-memory.json
```

### 2. 构建 OPD2409 安装包
```sh
# 零构建前置预检
python3 tools/build bundle --board opd2409 \
  --inputs /path/to/inputs \
  --output /path/to/build \
  --layout android-macos \
  --dry-run

# 正式构建（产物位于 /path/to/build/bundle-android-macos）
python3 tools/build bundle --board opd2409 \
  --inputs /path/to/inputs \
  --output /path/to/build \
  --layout android-macos
```

### 3. 只读预览与正式安装
> 正式安装会重新分区并清空全部用户数据，首次安装生成的 `--work/backup/` 目录请永久妥善离线保存，切勿覆盖或上传网络。

```sh
# 第一步：只读预览（不写入任何数据，核对 GPT 与全部 PLAN）
python3 tools/install --board opd2409 \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/bundle-android-macos \
  --layout android-macos \
  --work /path/to/private-install

# 第二步：确认预览无误后执行正式刷入
python3 tools/install --board opd2409 \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/bundle-android-macos \
  --layout android-macos \
  --work /path/to/private-install \
  --erase-android
```

首次开机默认账户 `erhai`、密码 `yzddmr6`（详见 [docs/FAQ.md](docs/FAQ.md)），进入桌面后请在终端执行 `passwd` 修改密码。

### 4. 离线回归测试
```sh
python3 tests/installer/test_opd2409_port.py -v
python3 -m unittest boot/menu/test_config.py -v
python3 -m unittest tests/installer/test_install.py
```

---

## 审计与移植文档

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md)：OPPO Pad 4 Pro（OPD2409）只读硬件、6 LUN GPT、15 项固件比对与实机探针审计
- [HARDWARE_DIFF.md](HARDWARE_DIFF.md)：OPD2409 与 OPD2413 硬件差异及上游 GPU/WindowServer 修复核查
- [PORTING_PLAN.md](PORTING_PLAN.md)：阶段一至阶段四全周期移植与实机验证记录
- [RECOVERY_PLAN.md](RECOVERY_PLAN.md)：安全红线、冷备份清单与救砖/恢复原厂 Android 方案
- 上游一加 `OPD2413` 资料（仅供参考，不是 OPPO 操作指南）：[构建](docs/BUILD.md) · [安装与恢复](docs/INSTALL.md) · [FAQ](docs/FAQ.md) · [架构](docs/ARCHITECTURE.md)

---

## 致谢与许可

- 本项目基于 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos)（`v0.10.0`）二次开发，核心 XNU 补丁、原生驱动、UEFI/UniXNU 启动链与安装器框架均源自上游作者及其引用项目（UniXNU、Leo Zhang 的 UniXNU-xiaomipad8pro、Droid-VM、Mesa/Turnip、SunUEFI 等），完整来源与许可声明见 [NOTICE](NOTICE)。
- 原创代码采用 BSD-2-Clause-Patent，XNU 补丁采用 APSL-2.0，取自 Linux 的代码采用 GPL-2.0-only，Mesa/Turnip 补丁采用 MIT，项目图片采用 CC-BY-4.0。以各文件 SPDX 标识及 [LICENSES/](LICENSES/) 全文为准。本仓库仅发布源码，不提供也不分发任何构建产物与 Apple 二进制文件。

## 免责声明

<details>
<summary>下载、构建、安装或使用本项目，即表示你已阅读并同意以下条款（点击展开）</summary>

- 本项目为实验性独立适配版本，按“现状”提供，不附带任何明示或默示担保。
- 解锁 Bootloader、重新分区和安装第三方系统存在风险，可能导致数据丢失、设备无法启动或失去保修。请自行评估风险并在操作前完成完整备份。
- 在任何情况下，本项目维护者、上游作者及贡献者均不对因使用本项目导致的任何直接或间接损失承担责任。
- 本项目与 Apple、Qualcomm、OPPO、OnePlus 均无关联，也未获得其认可。macOS 是 Apple Inc. 的商标。本仓库不包含也不分发任何 Apple 二进制文件与 macOS 系统文件，所有 Apple 文件均由用户在本地自行合法获取并遵守其软件许可协议。

</details>
