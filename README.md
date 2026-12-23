<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# OPPO Pad 4 Pro（OPD2409）运行原生 macOS

**OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`）实机验证与上游 `v0.14.0` 同步仓**

[![base](https://img.shields.io/badge/base-v0.14.0-brightgreen)](CHANGELOG.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3%20(26C62)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[上游合入说明](#重要进展上游-v0140-已正式合入-opd2409-支持) · [从 0.13.x 保留数据升级](#从-013x-保留数据升级到-v0140不重装系统) · [全新安装](#全新安装平板端一键触控安装) · [实机验证](#实机验证状态) · [本仓附加能力](#本仓保留的-opd2409-专属能力) · [审计文档](#审计与移植文档) · [English](README.en.md)

</div>

> **预览版与数据警示**：全新安装会重新分区并**清除平板上的全部用户数据**（Android、Linux、macOS）；从 `v0.13.x` 升级请走下方[保留数据升级路线](#从-013x-保留数据升级到-v0140不重装系统)。操作前请做好个人数据与原厂关键分区冷备份（详见 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)），并阅读文末[免责声明](#免责声明)。

## 重要进展：上游 `v0.14.0` 已正式合入 OPD2409 支持

上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) 在 **`v0.14.0`（commit `190aa67f`）** 中，依据本仓实机审计成果（[DEVICE_AUDIT.md](DEVICE_AUDIT.md) 与 [HARDWARE_DIFF.md](HARDWARE_DIFF.md)），已正式将 **OPPO Pad 4 Pro（`OPD2409`，Project ID `24924`，`super_last_lba = 3643623`）** 作为原生型号变体（`boards/erhai/board.toml` 的 `[[variants]]`）合入主线：

- **预构建包 100% 原生兼容**：本仓自 `v0.14.0` 起不再维持会破坏预构建指纹的私有板级分叉（已移除旧 `boards/opd2409/` 与 `tools/boards.py`），与上游 `v0.14.0` 核心源码字节级一致，可直接通过 `tools/build bundle --model opd2409 --prebuilt auto` 复用上游官方预构建包（无需 Docker、Xcode 或漫长编译）。
- **平板端安装器自动识别**：上游 `v0.14.0` Release 提供的 `installer.img` 通过 UFS GPT 分区表（`#14 super` 结束 LBA `3643623`）与 `project_ids = ["24924"]` 自动识别 OPPO Pad 4 Pro，跨机型刷写仍会被零写入拒绝。
- **保留 ColorOS 17 与 Windows 串口加固**：本仓新增独立入口 [`tools/install-opd2409`](tools/install-opd2409)（不改变预构建包指纹），为 ColorOS 17 原厂 ABL 与 Windows 串口环境提供 `fastboot boot` v2 试跑回退与 512 KiB 分片 SHA-256 下载。

---

## 从 0.13.x 保留数据升级到 v0.14.0（不重装系统）

> **能否不重装系统升级？可以。**
> 从 `v0.13.x`（以及使用相同分区布局的旧版本）升级到 `v0.14.0`，走电脑路线 `update` 会**完整保留 Data 卷（你的账户、个人文件、已装应用与系统设置）以及 Android / Ubuntu 分区**。
>
> **注意两点**：
> 1. **不要**用 `installer.img` 在平板欢迎屏选“重装 macOS”（那会清空 macOS 数据）；`0.13.x` 是电脑安装的，ESP 上没有平板端“更新”所需的 `EFI/DARWIN/scan/`，因此平板端“更新”仅对从 `v0.14.0` 平板安装器装好的系统生效。
> 2. 构建时**不要**加 `--update-only`：`v0.14.0` 更新了系统卷中的后台服务配置（恢复 Spotlight、“应用程序”、SMB RPC、SSO 等），`update` 会利用 `v0.14.0` 新增的**四步安全换系统卷机制**，在原 APFS 容器的空闲空间（需预留约 **20 GiB** 可用空间）替换 System 卷与 Preboot 卷，Data 卷完全不动。

### 1. 前置核对：确认原布局与自定义分区参数

开始构建前，请核对旧安装记录（如 `--work/install-state.json` 或 `install.log`）中已装系统的精确参数：

- **必须保持一致的参数**：`--layout`（如 `android-macos`）、`--disk-gib`（256 GB 机型加 `--disk-gib 256`）以及自定义容量参数（例如当初装机用了 `--android-gib 50` 或 `--linux-gib`，本次构建必须原样传回，否则升级时会因 `macos partition size differs from bundle` 被拒绝）。
- **构建环境与空间**：x86_64 Linux 或 Windows + WSL2（推荐原生 `ext4` 虚拟盘挂载如 `/srv/opd2409-build`，确保可用空间 ≥ 80 GiB 且 `/dev/kvm` 可用）。
- **备份与复用**：将新版本输出到独立目录（保留旧版 `bundle-<布局>` 以便回退）；`--inputs` 指向原缓存目录可复用已下载的 Apple `26C62` 文件。

### 2. 在电脑上构建 OPD2409 完整安装包（复用上游预构建包）

在 Linux 或 WSL2 中拉取本仓最新代码，先做 `--dry-run` 预检确认计算出的 `System disk` 大小与已装系统一致，再正式构建（以下示例以 512 GB `android-macos` 为例，若曾自定义 `--android-gib 50` 请一并加上）：

```sh
# 可选：零构建预检，核对 Preflight 与 System disk 容量
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v0.14.0-android-macos \
  --dry-run
# 如当初自定义过 Android 分区大小（例如 50 GiB），请加上：--android-gib 50

# 正式构建（自动下载并校验上游 v0.14.0 预构建包，无需 Docker / Xcode / KDK）
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v0.14.0-android-macos
```

### 3. Windows + WSL2 透传平板 USB（如使用原生 Linux 可跳过）

升级过程中，平板会在 **Bootloader Fastboot（`18d1:d00d`）** 与 **RAM Installer 串口（`1d6b:0104`）** 之间自动切换多次。在 Windows + WSL2 下建议使用 `usbipd-win` 保持自动重连：

1. 平板进入 **bootloader fastboot**（启动菜单选 `Fastboot`，或按住 `电源键 + 音量下键` 约 10 秒）并连上电脑；
2. 首次共享需在管理员 PowerShell 中对对应 BUSID 执行一次绑定（如安装了 UsbDk 过滤器需加 `--force`）：
   ```powershell
   usbipd list
   usbipd bind --force -b <BUSID>
   ```
3. 打开一个 PowerShell 窗口运行以下自动透传循环（升级全程保持开启，升级完成后按 `Ctrl+C` 停止）：
   ```powershell
   while ($true) {
       $out = usbipd list 2>&1 | Out-String
       foreach ($line in ($out -split "`r?`n")) {
           if ($line -match '^(\d+-\d+)\s+(18d1:d00d|1d6b:0104)\s+.*?\s+(Shared(?:\s+\(forced\))?|Not shared)\s*$') {
               $bus = $matches[1]
               if ($matches[3] -eq 'Not shared') { usbipd bind --force -b $bus 2>&1 | Out-Null }
               usbipd attach --wsl -b $bus 2>&1 | Out-Null
           }
       }
       Start-Sleep -Seconds 2
   }
   ```
4. 在 WSL2 中确认识别成功且状态正确（三项应分别为 `is-userspace: no`、`current-slot: a`、`unlocked: yes`）：
   ```sh
   fastboot devices
   fastboot -s <DEVICE_SERIAL> getvar is-userspace 2>&1
   fastboot -s <DEVICE_SERIAL> getvar current-slot 2>&1
   fastboot -s <DEVICE_SERIAL> getvar unlocked 2>&1
   ```

### 4. 只读预览并执行保留数据升级

由于 `v0.14.0` 将启动守卫计数迁移至 `macos_nvram` 分区，升级过程会触发 `boot_a: re-hook required`。**如果你的平板运行 ColorOS 17（如 `F.33`）或在 Windows 串口环境下执行升级，请使用 [`tools/install-opd2409`](tools/install-opd2409)**（ColorOS 15/16 且原生 Linux 主机也可直接使用 `tools/install`）：

```sh
# 第一步：只读预览（零写入，核对型号识别、Installed/Candidate VERSION、System 与 boot_a 状态）
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v0.14.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v0.14.0

# 第二步：确认预览输出 "Read-only update plan. Add --execute..." 后执行正式升级
# （约 5–8 分钟，期间平板会自动试启动一次 macOS 并复位校验，请勿拔线或断电）
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v0.14.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v0.14.0 \
  --execute
```

### 5. 升级后核对与旧文件清理建议

- **核对版本号**：平板自动重启进入 macOS 桌面后，在“终端”执行：
  ```sh
  ioreg -p IODeviceTree -n chosen -r -l | grep system-firmware-version
  ```
  确认输出包含 `0.14.0`；旧版 `BOOT.BIN` / `UniXNU.efi` 已自动保留为 `BOOT.PREV.BIN` / `UniXNU.prev.efi`，升级前备份位于 `--work/update-backup/`。
- **含 Ubuntu 的布局**：`v0.14.0` 起启动失败计数保存在 `macos_nvram`，升级后请在平板 Ubuntu 中更新同一版本源码并重新运行一次 `sudo tools/boot-switch/linux/install`。
- **历史构建文件去留**：
  - **务必永久保留**：首次安装的 `--work/backup/`（原厂 GPT / `boot_a` / `init_boot_a` / `vendor_boot_a`，用于日后恢复原厂 Android）；
  - **建议保留复用**：`--inputs` 中的 Apple `26C62` 镜像缓存；
  - **确认稳定后可清理**：旧版 `Xcode` / `KDK` / Docker 构建镜像、`erhai-memory.json`（`v0.13.0+` 改为开机动态计算内存表）以及旧版 `bundle-*` 目录。

---

## 全新安装（平板端一键触控安装）

> **版本提示**：本仓已实测通过的是 OPD2409（F.33、16 GB / 512 GB）使用电脑从 `v0.13.1` 保留数据升级到 `v0.14.0`，不是平板端全新安装。上游 [`v0.14.1` 预览版](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v0.14.1) 已修复 `v0.14.0` 平板端全新安装时的分区错误；本仓尚未完成 `v0.14.1` 的 OPD2409 实机验证。下方仅保留 `v0.14.0` 上游流程作为参考，不代表已验证可用。

如果是**首次安装**，或不需要保留原 macOS 数据，上游从 `v0.14.0` 起提供无需 x86_64 Linux 电脑或本地构建的平板端触控安装流程：

1. 从上游 [`v0.14.0` Release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v0.14.0) 下载 `installer.img`；
2. 平板进入 bootloader fastboot（核对 `is-userspace: no`、`current-slot: a`、`unlocked: yes`），连接电脑运行：
   ```sh
   fastboot -s <DEVICE_SERIAL> boot installer.img
   ```
3. 拔掉数据线并接上充电器，在平板触控界面确认识别型号为 **OPPO Pad 4 Pro（OPD2409）**，选择布局与语言地区、连接 Wi-Fi、按住确认即可由平板自行下载并完成安装。
4. 开机菜单中的**“安装与更新”**使用当前已安装版本的安装环境，不能保证跨版本升级。例如，上游明确说明 `v0.14.0` 无法通过该入口直接升级至 `v0.14.1`；请以目标版本的发布说明为准，勿将上游升级流程视为 OPD2409 已验证结果。完整说明见 [docs/INSTALL.md](docs/INSTALL.md)。

> **ColorOS 17 特别提示**：`installer.img` 为 Android v2 引导镜像，在 ColorOS 17（`F.33`）原厂 ABL 上可直接 `fastboot boot` 启动。不要升级尚未验证能否进 fastboot 的更高版本原厂固件（详见 [docs/INSTALL.md#不要接收-android-的系统更新](docs/INSTALL.md#不要接收-android-的系统更新)）。

---

## 实机验证状态

| 验证项目 | 实测结果 |
| --- | --- |
| 实测设备 | OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`，16 GB RAM + 512 GB UFS） |
| 原厂基线系统 | ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`），原厂 ABL（无需降级或替换 `abl_a`） |
| 验证布局 | **`android-macos` 双系统**（实机同时验证默认 `userdata` `16 GiB` 与自定义 `--android-gib 50` 布局） |
| UFS 几何参数 | `#14 super` 截止 LBA **`3643623`**，`#15 userdata` 起始 LBA **`3643624`**；512 GB `android-macos`/`macos` 系统盘精确容量 **`453474 MiB`**（`--android-gib 50` 为 `418659 MiB`） |
| `v0.14.0` 实机升级 | 已于 `v0.13.1` → `v0.14.0` 完成不重装保留数据升级实机验证（Windows + WSL2 `usbipd-win`，`--prebuilt auto` 构建 + `tools/install-opd2409 update --execute`，用时约 7 分 49 秒，ESP 与 `boot_a` 全量校验通过，Data 卷与 Android 分区零写入） |
| 历史验证里程碑 | 已于 `v0.10.0` ~ `v0.14.0` 完成全链路实机验证，并推动 `OPD2409` 正式合入上游 `v0.14.0` |

### 系统能力概览（同步上游 `v0.14.0`）

✅ 支持　🟡 部分支持　❌ 暂不支持

| 状态 | 功能 | 说明 |
| :---: | --- | --- |
| ✅ | 系统与升级 | 原生运行 **macOS 27.3 正式版（`26C62`）**；支持平板端触控安装、开机菜单“安装与更新”、`tools/install update` 换系统卷保留 Data 卷、以及 `macos_nvram` 启动守卫（告别启动失败循环重启） |
| ✅ | 存储与性能 | UFS Auto-Hibern8（150 ms）与硬件一致性 DMA（顺序读写快约 1.6–2.2×，4K 随机快约 2×），`mach_absolute_time` 快速路径（约 170 → 40 ns），正确报告大小核拓扑、二级缓存与主频，支持系统低电量模式 |
| ✅ | 显示与图形 | Adreno 830 硬件加速（Metal 修复 Blender EEVEE 渲染与 Telegram 闪退），13.2 英寸 3392×2400 120 Hz，Display P3 广色域、非 200% 缩放无接缝、真实帧率 HUD，屏幕共享标准模式不再黑屏 |
| ✅ | 通信、外设与快充 | WCN7860 Wi-Fi（WPA3-SAE、802.11 省电、事件驱动 AirDrop）、蓝牙、USB 外设中断修复（U 盘/外接硬盘可用）、**80 W SUPERVOOC 快充**、六扬声器与双麦、原装键盘盖（含蓝牙模式 Mac 键位与 ADSP 内存修复）、压感手写笔与 `CPS8601` 磁吸笔充 |
| ✅ | 系统服务与菜单 | **Spotlight 与“应用程序”恢复可用**，SMB RPC 与企业单点登录恢复，状态栏支持直接重启进 Fastboot，多系统支持 `boot-switch` 切换 |
| 🟡 | 睡眠 / 相机 | 支持深度睡眠（电源键唤醒；约每 8 次开机有一次单核无法睡眠），前置系统摄像头与后置拍照（后置仅拍照） |
| ❌ | 限制项 | 暂不支持外接显示器、macOS 在线系统更新、FileVault、XProtect、iCloud 高级数据保护、Safari WebGPU 与 x86 应用 |

---

## 本仓保留的 OPD2409 专属能力

相比直接克隆上游 `yzddmr6/onepluspad-2pro-macos`，本仓在不破坏上游 `v0.14.0` 预构建指纹的前提下保留了四项 OPPO Pad 4 Pro 专属增强：

1. **[`tools/install-opd2409`](tools/install-opd2409)（ColorOS 17 + Windows 兼容入口）**：
   - 在 ColorOS 17 原厂 ABL 对 Android v4 `boot-target.img` 执行 `fastboot boot` 报 `Invalid Parameter` 时，自动生成同源 Android v2 Stage 0 + UEFI 试跑镜像并完成 `macos_nvram` `(0, 0, 0, 0)` 启动健康检验（同时覆盖全新安装 `verify_boot_target` 与保留数据升级 `update_boot`）。
   - 将串口下载升级为 **512 KiB 分片 + 逐片 SHA-256 校验 + 最多 3 次重试 + 整包校验**，消除 Windows `usbser.sys` 接收 96 MiB `boot_a` 时的丢包。
2. **[`.gitattributes`](.gitattributes) 纯 `LF` 检出约束**：强制文本文件 `eol=lf`，避免在 Windows/WSL 下检出引入 `CRLF` 导致预构建指纹漂移或脚本执行异常。
3. **[`tests/installer/test_opd2409_port.py`](tests/installer/test_opd2409_port.py) 离线回归套件**：验证 `boards/erhai/board.toml` 中 `opd2409` 变体参数、`super_last_lba = 3643623`、`453474 MiB` 精确分区计划、跨机型拒绝保护、`tools/install-opd2409` 的 ColorOS 17 回退与分片下载，以及预构建组件指纹与上游 `v0.14.0` 完全一致。
4. **完整 OPD2409 实机审计与移植文档**：保留 [DEVICE_AUDIT.md](DEVICE_AUDIT.md)、[HARDWARE_DIFF.md](HARDWARE_DIFF.md)、[PORTING_PLAN.md](PORTING_PLAN.md)、[RECOVERY_PLAN.md](RECOVERY_PLAN.md)。

### 运行离线回归测试

```sh
python3 -m unittest tests/installer/test_opd2409_port.py -v
python3 -m unittest tests/installer/test_install.py -v
```

---

## 审计与移植文档

- [DEVICE_AUDIT.md](DEVICE_AUDIT.md)：OPPO Pad 4 Pro（OPD2409）只读硬件、6 LUN GPT、15 项固件比对与实机探针审计
- [HARDWARE_DIFF.md](HARDWARE_DIFF.md)：OPD2409 与 OPD2413 硬件差异核查
- [PORTING_PLAN.md](PORTING_PLAN.md)：阶段一至阶段四全周期移植与实机验证记录
- [RECOVERY_PLAN.md](RECOVERY_PLAN.md)：安全红线、冷备份清单与救砖/恢复原厂 Android 方案
- 上游官方完整文档（自 `v0.14.0` 起已涵盖 OPD2409）：[安装、升级与恢复](docs/INSTALL.md) · [构建与电脑升级](docs/BUILD.md) · [常见问题](docs/FAQ.md) · [架构](docs/ARCHITECTURE.md)

---

## 致谢与许可

- 本项目同步自上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos)（`v0.14.0`），核心 XNU 补丁、原生驱动、UEFI/UniXNU 启动链与平板安装器框架均源自上游作者及其引用项目（UniXNU、Leo Zhang 的 UniXNU-xiaomipad8pro、Droid-VM、Mesa/Turnip、SunUEFI 等），完整来源与许可声明见 [NOTICE](NOTICE)。
- 原创代码采用 BSD-2-Clause-Patent，XNU 补丁采用 APSL-2.0，取自 Linux 的代码采用 GPL-2.0-only，Mesa/Turnip 补丁采用 MIT，项目图片采用 CC-BY-4.0。以各文件 SPDX 标识及 [LICENSES/](LICENSES/) 全文为准。本仓库仅发布源码，不提供也不分发任何构建产物与 Apple 二进制文件。

## 免责声明

<details>
<summary>下载、构建、安装或使用本项目，即表示你已阅读并同意以下条款（点击展开）</summary>

- 本项目为实验性社区适配版本，按“现状”提供，不附带任何明示或默示担保。
- 解锁 Bootloader、重新分区和安装第三方系统存在风险，可能导致数据丢失、设备无法启动或失去保修。请自行评估风险并在操作前完成完整备份。
- 在任何情况下，本项目维护者、上游作者及贡献者均不对因使用本项目导致的任何直接或间接损失承担责任。
- 本项目与 Apple、Qualcomm、OPPO、OnePlus 均无关联，也未获得其认可。macOS 是 Apple Inc. 的商标。本仓库不包含也不分发任何 Apple 二进制文件与 macOS 系统文件，所有 Apple 文件均由用户在本地自行合法获取并遵守其软件许可协议。

</details>
