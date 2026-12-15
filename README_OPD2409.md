<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPPO Pad 4 Pro（OPD2409）原生 macOS 独立适配版

本仓库是基于上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) **`v0.10.0`（commit `bd4b5fc`）** 开发的 **OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`）** 独立板级适配与安装工具链。

> **免责与许可**：本仓库仅发布开源代码、独立板级配置与审计文档，**不包含也不分发**任何 Apple 系统/SDK/KDK 文件、个人备份或单机校准数据。所有构建均在用户本地完成，并严格遵循上游 [README.md](README.md)、[NOTICE](NOTICE) 与 [LICENSES/](LICENSES/) 许可条款。

---

## 一、实机验证状态

| 验证项目 | 实测环境与结果 |
| --- | --- |
| 目标机型 | OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`），Project ID `24924`，16 GB RAM + 512 GB UFS |
| 原厂基线系统 | ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`），原厂 ABL（无需降级或替换 `abl_a`） |
| 验证布局 | **`android-macos` 双系统**（`userdata` `16 GiB` + `macos_esp` `1 GiB` + `macos_nvram` `8 MiB` + `macos` `442.86 GiB` / 系统盘 `453474 MiB`） |
| 零写入探针与试跑 | RAM installer（Linux 7.4.0）、本机 `ram-memory.json` 导出、v2 Stage 0 + UEFI 试跑进入 macOS 27.3 桌面与 PMIC SDAM2 健康计数清零 `(0,0,0,0)` **全部实机通过** |
| 正式安装与冷启动 | 全量 10/10 产物 SHA-256 校验、GPT 改写、`boot_a` 全量 96 MiB 读回校验与 UniXNU 双系统冷启动 **全部通过** |

---

## 二、核心适配与工程改进（对比上游 `v0.10.0`）

1. **独立板级解耦与强隔离（不破坏上游 `erhai`）**
   - 完整保留上游 `boards/erhai/`（OPD2413），新增独立目录 `boards/opd2409/`（`board.toml`、`opd2409.dts`、`gop.toml`、`PanelReset.h`）。
   - 新增统一板级注册表 [`tools/boards.py`](tools/boards.py)，实现 `Project ID (24924) ↔ 板级配置 (opd2409) ↔ 受保护 GPT 几何` 三重强绑定，彻底拦截 OPD2413 与 OPD2409 之间的跨机型混刷（OPD2409 `super` 截止于 LBA `3643623`、`userdata` 起始于 `3643624`，与 OPD2413 的 `3617585`/`3617586` 相差约 `101.7 MiB`）。
   - 全链路构建、内核集合、UEFI 菜单与安装脚本均已解耦并支持 `--board opd2409` / `ERHAI_BOARD=opd2409`，UniXNU 启动菜单标题显示 **`OPPO Pad 4 Pro`**。
2. **ColorOS 17 ABL 试跑兼容**
   - 实机验证发现 ColorOS 17 原厂 ABL 的 `fastboot boot` 会拒绝 Android header v4 镜像（即使对未修改的原厂 `boot_a.img` 也返回 `Invalid Parameter`），但放行 Android v2 镜像且正常冷启动 UFS `boot_a` 完整支持 v4。
   - [`tools/installer/main.py`](tools/installer/main.py) 在 `verify_boot_target()` 中新增针对该错误的自动回退：使用同一份 `stage0.bin`、`uefi-esp.img` 与板级配置生成匹配 v2 试跑镜像完成端到端 PMIC SDAM2 `(0,0,0,0)` 启动健康验证，**不跳过或弱化任何守卫检查**。
3. **跨平台构建与大容量串口传输加固**
   - 增加 `.gitattributes` 与 [`tools/installer-build`](tools/installer-build) 的 initramfs 纯 `LF` 规范化及 `runnable()` CRLF shebang 硬拒门禁，防止 Windows 检出导致 Linux `init` `panic=10`。
   - 将 [`tools/installer/transport.py`](tools/installer/transport.py) 的串口下载升级为 **512 KiB 分片 + 逐片 SHA-256 校验与自动重试**，解决 Windows `usbser.sys` 接收 96 MiB `boot_a` / `vendor_boot_a` 备份流时的缓冲溢出问题。

---

## 三、快速构建与安装命令（`--board opd2409`）

完整构建环境、Apple SDK/KDK 输入准备与安全红线请阅读 [docs/BUILD.md](docs/BUILD.md)、[PORTING_PLAN.md](PORTING_PLAN.md) 与 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)。

### 1. 仅构建 RAM Installer 并零写入提取本机内存表（强烈建议）
> **重要**：必须使用 RAM installer 实机导出的 `ram-memory.json` 作为构建内存表（不要直接使用原厂 Android `/sys/firmware/fdt` 转换文件，两者低位保留区不同会导致安装器 `check_memory()` 拒绝写入）。

```sh
python3 tools/installer-build --board opd2409 \
  --inputs /path/to/inputs \
  --output /path/to/ram-installer

python3 tools/install inspect --board opd2409 \
  --serial <DEVICE_SERIAL> \
  --installer-image /path/to/ram-installer/installer.img \
  --memory-output /path/to/inputs/erhai-memory.json
```

### 2. 构建 OPD2409 安装包（支持 `macos` / `android-macos` / `linux-macos` / `android-linux-macos`）
```sh
# 先做零构建前置预检
python3 tools/build bundle --board opd2409 \
  --inputs /path/to/inputs \
  --output /path/to/build \
  --layout android-macos \
  --dry-run

# 正式构建（输出位于 /path/to/build/bundle-android-macos）
python3 tools/build bundle --board opd2409 \
  --inputs /path/to/inputs \
  --output /path/to/build \
  --layout android-macos
```

### 3. 只读安装预览与正式安装
> ⚠️ 正式安装加上 `--erase-android` 会重新分区并清空平板全部用户数据，务必提前完成个人数据备份与原厂分区冷备（参见 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)）。

```sh
# 第一步：只读预览（零写入，核对分区表、memory_sha256 与全部 PLAN 指令）
python3 tools/install --board opd2409 \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/bundle-android-macos \
  --layout android-macos \
  --work /path/to/private-install

# 第二步：确认无误后执行正式刷入
python3 tools/install --board opd2409 \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/bundle-android-macos \
  --layout android-macos \
  --work /path/to/private-install \
  --erase-android
```

### 4. 运行离线回归测试
```sh
python3 tests/installer/test_opd2409_port.py -v
python3 -m unittest boot/menu/test_config.py -v
python3 -m unittest tests/installer/test_install.py
```

---

## 四、项目审计与移植文档索引

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md)：OPPO Pad 4 Pro（OPD2409）只读硬件、6 LUN GPT、15 项固件比对与实机探针审计
- [HARDWARE_DIFF.md](HARDWARE_DIFF.md)：OPD2409 与 OPD2413 硬件差异及上游 GPU/WindowServer 修复核查
- [PORTING_PLAN.md](PORTING_PLAN.md)：阶段一至阶段四全周期移植验证记录
- [RECOVERY_PLAN.md](RECOVERY_PLAN.md)：安全红线、冷备份清单与救砖/还原原厂 Android 方案
- [README.md](README.md)：上游原版项目说明、支持状态、默认账户与许可声明

---

## 五、致谢

核心架构、XNU 补丁、原生驱动、UEFI/UniXNU 引导链与安装器框架全部源自 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) 及其上游社区（详见 [NOTICE](NOTICE)）。本仓仅在其 `v0.10.0` 基线上完成面向 OPPO Pad 4 Pro（`OPD2409`）的独立硬件审计、板级解耦适配、ColorOS 17 实机验证与跨平台工具加固。
