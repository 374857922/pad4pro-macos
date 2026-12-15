<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# OPPO Pad 4 Pro（OPD2409）运行原生 macOS

**OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`）独立适配分支**

[![base](https://img.shields.io/badge/base-v0.10.0-orange)](CHANGELOG.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[重要声明](#重要声明不与一加平板-2-pro-通用) · [实机验证状态](#实机验证状态) · [核心适配改动](#核心适配改动) · [构建与安装](#构建与安装) · [审计文档](#审计与移植文档) · [致谢与许可](#致谢与许可) · [English](README.en.md)

</div>

> **预览版与数据警示**：安装会重新分区并**清除平板上的全部用户数据**（Android、Linux、macOS），请务必在操作前完成个人数据及原厂关键分区冷备份（详见 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)），并阅读文末的[免责声明](#免责声明)。

## 重要声明：不与一加平板 2 Pro 通用

本项目基于上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) **`v0.10.0`（commit `bd4b5fc`）** 独立开发，面向 **OPPO Pad 4 Pro（国行 `OPD2409` / `OP615CL1`，Project ID `24924`）**，**与一加平板 2 Pro（`OPD2413`，Project ID `24926` / `24976`）不通用**：

- **UFS 分区几何不同**：OPD2409 的 `#14 super` 分区截止于 LBA **`3643623`**、`#15 userdata` 起始于 LBA **`3643624`**（比 OPD2413 的 `3617585` / `3617586` 大约 `101.7 MiB`），512 GB 机型 `android-macos` / `macos` 系统盘精确容量为 **`453474 MiB`**（OPD2413 为 `453578 MiB`）。
- **严格跨机型防护**：直接混刷 OPD2413 与 OPD2409 的安装包会破坏 `super` 尾部导致原厂 Android 无法启动。本仓通过统一板级注册表 [`tools/boards.py`](tools/boards.py) 实现 **`Project ID (24924) ↔ 板级配置 (boards/opd2409) ↔ 14 个受保护分区精确边界`** 三重强绑定，跨机型刷写会被安装器零写入直接拒绝。
- **独立内存表绑定**：不同系统/内存规格的物理内存保留区存在差异，构建与安装必须匹配本机通过 RAM installer 导出的 `ram-memory.json`（`memory_sha256` 强校验）。

---

## 实机验证状态

| 验证项目 | 实测结果 |
| --- | --- |
| 实测设备 | OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`，16 GB RAM + 512 GB UFS） |
| 原厂基线系统 | ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`），原厂 ABL（无需降级或替换 `abl_a`） |
| 验证布局 | **`android-macos` 双系统**（`userdata` `16 GiB` + `macos_esp` `1 GiB` + `macos_nvram` `8 MiB` + `macos` `442.86 GiB`） |
| RAM 探针与试跑 | 主线 Linux 7.4.0 RAM installer、本机 `ram-memory.json` 导出、v2 Stage 0 + UEFI 试跑进入 macOS 27.3 桌面与 PMIC SDAM2 守卫归零 `(0,0,0,0)` 全部实机通过 |
| 正式安装与开机 | 10/10 产物 SHA-256 校验、GPT 改写、双系统 `boot_a` 全量 96 MiB 读回校验与 UniXNU 图形菜单冷启动全部通过 |

### 系统能力概览（继承上游 `v0.10.0`）

✅ 支持　🟡 部分支持　❌ 暂不支持

| 状态 | 功能 | 说明 |
| :---: | --- | --- |
| ✅ | 系统与性能 | 原生运行 macOS 27.3（无虚拟化），骁龙 8 至尊版八核 CPU 全启用，16 GB 机型可用约 14.8 GiB |
| ✅ | 显示与触控 | Adreno 830 硬件加速，13.2 英寸 3392×2400 120 Hz，原生多点触控、亮度/自动亮度与四向旋屏 |
| ✅ | 通信与外设 | Wi-Fi（WCN7860）、蓝牙、六扬声器播放与双麦录音、原装磁吸键盘盖/触控板、主动压感手写笔 |
| ✅ | 多系统共存 | 支持 `macos`、`android-macos`、`linux-macos`、`android-linux-macos` 四种布局，通过 UniXNU 菜单（标题 `OPPO Pad 4 Pro`）或 `boot-switch` 切换 |
| 🟡 | 睡眠 / 相机 / USB-C | 支持深度睡眠（电源键唤醒）、ErhaiCamera 拍照、部分 USB-C 外设与 OTG |
| ❌ | 限制项 | 暂不支持外接显示器、系统在线更新、FileVault、x86 应用与依赖 Apple 安全芯片的高级数据保护 |

---

## 核心适配改动

1. **独立板级目录与全链路解耦**
   - 新增独立板级目录 [`boards/opd2409/`](boards/opd2409/)（`board.toml`、`opd2409.dts`、`gop.toml`、`PanelReset.h`），完整保留上游 `boards/erhai/` 原样不动。
   - 新增 [`tools/boards.py`](tools/boards.py)，并将 `tools/build`、`tools/installer/*`、`tools/installer-build`、`tools/installer-pack`、`boot/menu/config.py` 等全链路构建与安装脚本改造为支持 `--board opd2409` / `ERHAI_BOARD=opd2409`。
2. **ColorOS 17 ABL 试跑兼容**
   - 实测 ColorOS 17 原厂 ABL 的 `fastboot boot` 会拒绝 Android header v4 镜像（即使对原厂未修改 `boot_a.img` 也返回 `Invalid Parameter`），但完全支持 Android v2 内存启动，且从 UFS `boot_a` 冷启动完整支持 v4。
   - [`tools/installer/main.py`](tools/installer/main.py) 在 `verify_boot_target()` 中新增自动回退：遇到该 ABL 拒绝时，自动用同一份 `stage0.bin`、`uefi-esp.img` 与板级配置生成匹配 v2 试跑镜像完成 PMIC SDAM2 `(0,0,0,0)` 启动健康验证，**零弱化任何安全门禁**。
3. **跨平台构建与串口传输加固**
   - 增加 `.gitattributes` 与 [`tools/installer-build`](tools/installer-build) 的 initramfs 纯 `LF` 规范化及 CRLF shebang 硬拒检查，防止 Windows 检出导致 Linux `init` `panic=10`。
   - 将 [`tools/installer/transport.py`](tools/installer/transport.py) 的串口下载升级为 **512 KiB 分片 + 逐片 SHA-256 校验与自动重试**，解决 Windows `usbser.sys` 接收 96 MiB `boot_a` / `vendor_boot_a` 备份流时的缓冲溢出丢包问题。

---

## 构建与安装

完整依赖环境与 Apple SDK/KDK 准备方法见 [docs/BUILD.md](docs/BUILD.md) 与 [docs/INSTALL.md](docs/INSTALL.md)。构建主机需 x86_64 Linux（或 Windows + WSL2 原生 `ext4` 虚拟盘，至少预留 100 GiB 空间与 12 GB+ 内存/Swap），以及你本地从 Apple Developer Downloads 获取的 `Xcode 26.5`、`Xcode 26.1` 与 `KDK 26.5.2 (25F84)`。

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
- [docs/BUILD.md](docs/BUILD.md) · [docs/INSTALL.md](docs/INSTALL.md) · [docs/FAQ.md](docs/FAQ.md) · [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)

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
