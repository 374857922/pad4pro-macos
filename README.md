<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

> 桌面 OTA 需要本仓库配套的 1.3+ 启动菜单、安装器和桌面组件。旧版请先通过本仓签名安装器升级。

<div align="center">

# OPPO Pad 4 Pro（OPD2409）运行原生 macOS

**OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`）上游 `v1.3.0` 适配分支**

[![base](https://img.shields.io/badge/base-v1.3.0-brightgreen)](CHANGELOG.md) ![board](https://img.shields.io/badge/board-OPD2409%20(24924)-blue) ![macOS](https://img.shields.io/badge/macOS-27.3.1%20(26C91)-lightgrey) [![license](https://img.shields.io/badge/license-BSD--2--Clause--Patent-blue)](LICENSES/)

[上游正式版说明](#重要里程碑上游发布首个正式版-v100opd2409-正式列为支持型号) · [平板端快速升级](#推荐平板端免构建保留数据升级到-v110) · [电脑端备用升级](#备用从电脑端构建并升级) · [实机验证](#实机验证状态) · [本仓附加能力](#本仓保留的-opd2409-专属能力) · [审计文档](#审计与移植文档) · [English](README.en.md)

</div>

> **本仓库的 DP 分支**（`integration/oppo-dp`）合入 OPPO 上游 `53c69bed` 与原项目 `v1.3.0`。下文的升级实测和预构建包来自上游。本分支的 USB-C 显示、双击唤醒与签名 OTA 要使用本仓库配套的构建产物，见[源码构建](docs/BUILD.md)。
>
> 用 `erhai-wake` 或 `sysctl machdep.erhai_touch_double_tap_wake` 管理息屏和深度睡眠双击唤醒，合盖时自动禁用。安装器支持本仓库的 GitHub 和局域网更新。升级前请备份数据并保留原安装包。外接屏建议先测正反插，再测热插拔、睡眠恢复、音频和供电扩展坞。
>
> 本分支已同步原项目 `dev`（`9a7f8d0d`）。当前锁定的 TurnipMetal `59a4371f` 已内置着色器阶段修复。[旧测试补丁](tests/turnipmetal/retain-stages.patch) 仅供复测 1.0.0 使用。
>
> **DP 分支升级**请使用[本仓库发布包](https://github.com/374857922/pad4pro-macos/releases)，或在安装器中选择「含测试版」。下方 v1.1.0 步骤仅供上游版本参考。本分支新增的扩容功能尚未打包发布。**从 Android 划出空间会清空 Android 用户数据。**

> **正式版与数据警示**：全新安装会重新分区并**清除平板上的全部用户数据**（Android、Linux、macOS）；已安装 macOS 的设备请按下方[保留数据升级说明](#推荐平板端免构建保留数据升级到-v110)操作。操作前请做好重要数据与原厂关键分区冷备份（详见 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)），并阅读文末[免责声明](#免责声明)。

## 重要里程碑：上游发布首个正式版 `v1.0.0`，OPD2409 正式列为支持型号

上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos) 经过 39 个预览版后，已于 `2026-12-27` 发布首个正式版 **`v1.0.0`（commit `4c19514f`）**，并将 **OPPO Pad 4 Pro（`OPD2409`，`super_last_lba = 3643623`，`project_ids = ["24924", "24926", "24976"]`）** 正式列为支持型号：

- **Metal 4 + 硬件光追 + 网格/瓦片着色器**：图形驱动独立为 [TurnipMetal](https://github.com/yzddmr6/TurnipMetal)，系统着色器编译率 **99.87%**，支持光线追踪、网格着色器、瓦片着色器、稀疏贴图、函数表与 GPU 生成命令。
- **5K 60 Hz / 4K 120 Hz 外接显示器 & 2% 过夜待机**：修复睡着后被空 USB-C 口唤醒，待机一晚约耗电 **2%**，亮屏空闲整机约 **2 W**；支持 H.264 / HEVC / VP9 / AV1 硬解（最高 8K，VP9 4K）与低延迟编码。
- **平板端全闭环升级**：装好 `v1.0.0` 之后，后续版本**无需电脑**，直接在启动菜单 → **“安装与更新”** → **“检查新版本”** 完成更新。
- **预构建包 100% 原生兼容**：本仓与上游 `v1.1.0` 核心源码同步，继续保留 [`tools/install-opd2409`](tools/install-opd2409)（不改变预构建指纹）供电脑端升级与 ColorOS 17 备用。

---

## 推荐：平板端免构建保留数据升级到 `v1.1.0`

本仓同步 [上游 v1.1.0](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v1.1.0) 修正版（`7e6ee04`）。维护者已于 2026-12-31 确认 OPD2409 在平板上完成升级；这不是全新安装或所有功能的验收报告。

- 已使用 `v0.17.0` 或更新版本且启动菜单正常：进入 **安装与更新 → 检查新版本**，更新安装环境；重启后再次进入 **安装与更新 → 更新到 1.1.0**。上游说明约 140 MiB，无需重装，保留数据、账户、应用和设置。
- 若曾使用 12 月 29 日短暂发布的故障版 `v1.1.0`、安装环境错误或没有可用更新入口，请按上游说明使用电脑启动修正版 `installer.img`。GitHub 公布的 SHA-256 为 `b50185bc977ec77c1ac256064fd006507e7a89118f4608d37904f1f247d34580`。
- 电脑端安装前需确认真正的 Bootloader Fastboot，且符合上游要求。若 Fastboot 一闪即回到 Android 或仅能进 Fastbootd，请暂停；不要把安装器刷入分区。参见 [安装指南](docs/INSTALL.md#进入-fastboot) 和 [Issue #1](https://github.com/cescqh-cloud/pad4pro-macos/issues/1)、[Issue #3](https://github.com/cescqh-cloud/pad4pro-macos/issues/3)。上游本次升级未验证能解决该问题。

本版上游主要改进：锁屏/登录与桌面统一屏幕键盘、横屏分体键盘、物理键截屏、外接显示与 USB 稳定性、XProtect 与文字识别恢复、TurnipMetal 1.1.0。上游勘误：“嘿 Siri” 因打包问题实际尚未可用。详细内容见 [更新记录](CHANGELOG.md)。

---

## 备用：从电脑端构建并升级

### 1. 前置核对：确认原布局与自定义分区参数

开始构建前，请核对旧安装记录（如 `--work/install-state.json` 或 `install.log`）中已装系统的精确参数：

- **必须保持一致的参数**：`--layout`（如 `android-macos`）、`--disk-gib`（256 GB 机型加 `--disk-gib 256`）或 `--disk-sectors`，以及自定义容量参数（例如当初装机用了 `--android-gib 50` 或 `--linux-gib`，本次构建必须原样传回，否则升级时会因 `macos partition size differs from bundle` 被拒绝）。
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
  --output /path/to/build/v1.1.0-android-macos \
  --dry-run
# 如当初自定义过 Android 分区大小（例如 50 GiB），请加上：--android-gib 50

# 正式构建（自动下载并校验上游 v1.1.0 预构建包，无需 Docker / Xcode / KDK）
python3 tools/build bundle \
  --model opd2409 \
  --layout android-macos \
  --prebuilt auto \
  --inputs /path/to/inputs \
  --output /path/to/build/v1.1.0-android-macos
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

**如果你的平板运行 ColorOS 17（如 `F.33`）或在 Windows 串口环境下执行升级，请使用 [`tools/install-opd2409`](tools/install-opd2409)**（ColorOS 15/16 且原生 Linux 主机也可直接使用 `tools/install`）：

```sh
# 第一步：只读预览（零写入，核对型号识别、Installed/Candidate VERSION、System 与 boot_a 状态）
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v1.1.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v1.1.0

# 第二步：确认预览输出 "Read-only update plan. Add --execute..." 后执行正式升级
# （期间如触发 boot_a re-hook 会自动试启动一次 macOS 并复位校验，请勿拔线或断电）
python3 tools/install-opd2409 update \
  --serial <DEVICE_SERIAL> \
  --bundle /path/to/build/v1.1.0-android-macos/bundle-android-macos \
  --work /path/to/work/update-v1.1.0 \
  --execute
```

### 5. 升级后核对与旧文件清理建议

- **核对版本号**：平板自动重启进入 macOS 桌面后，在“终端”执行：
  ```sh
  ioreg -p IODeviceTree -n chosen -r -l | grep system-firmware-version
  ```
  确认输出包含 `0.16.0`；旧版 `BOOT.BIN` / `UniXNU.efi` 已自动保留为 `BOOT.PREV.BIN` / `UniXNU.prev.efi`，升级前备份位于 `--work/update-backup/`。
- **含 Ubuntu 的布局**：若从 `0.13.x` 升级，启动失败计数改为保存在 `macos_nvram`，升级后请在平板 Ubuntu 中更新同一版本源码并重新运行一次 `sudo tools/boot-switch/linux/install`。
- **历史构建文件去留**：
  - **务必永久保留**：首次安装的 `--work/backup/`（原厂 GPT / `boot_a` / `init_boot_a` / `vendor_boot_a`，用于日后恢复原厂 Android）；
  - **建议保留复用**：`--inputs` 中的 Apple `26C62` 镜像缓存；
  - **确认稳定后可清理**：旧版 `Xcode` / `KDK` / Docker 构建镜像、`erhai-memory.json`（`v0.13.0+` 改为开机动态计算内存表）以及更早的 `bundle-*` 目录。

---

## 全新安装（平板端一键触控安装）

> **实测边界说明**：本仓已实测通过的是 OPD2409（F.33、16 GB / 512 GB）使用电脑从 `v0.13.1` 保留数据升级到 `v0.14.0`，**不是**平板端全新安装。上游自 `v0.14.1` 起修复了 `v0.14.0` 平板端全新安装时的分区错误（`Error converting to codepage 850`）。下方平板端流程仅作上游参考，不代表 OPD2409 平板端全新安装已完成实机验证。

如果是**首次安装**，或不需要保留原 macOS 数据，上游从 `v0.14.0` 起提供无需 x86_64 Linux 电脑或本地构建的平板端触控安装流程：

1. 从上游 [`v1.1.0` Release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/tag/v1.1.0) 下载 `installer.img`；
2. 平板进入 bootloader fastboot（核对 `is-userspace: no`、`current-slot: a`、`unlocked: yes`），连接电脑运行：
   ```sh
   fastboot -s <DEVICE_SERIAL> boot installer.img
   ```
3. 拔掉数据线并接上充电器，在平板触控界面确认识别型号为 **OPPO Pad 4 Pro（OPD2409）**，选择布局、语言地区与自定义管理员账户，连接 Wi‑Fi、按住确认即可由平板自行下载并完成安装。
4. 已安装 `v0.17.0` 或更新版本且启动菜单正常时，可按上方平板端更新流程升级。完整说明见 [docs/INSTALL.md](docs/INSTALL.md)。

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
| `v0.15.0` 实机升级 | 已于 `v0.14.0` → `v0.15.0` 完成不重装保留数据升级实机验证（`boot_a: unchanged`，用时约 1 分 24 秒；更新 TurnipMetal `BOOT.BIN` 至 137 MB 并保留 `BOOT.PREV.BIN`，完成双份 GPT A 槽启动成功标记，Data 卷与 `boot_a` 零写入） |
| `v0.16.0` 实机升级 | 已于 `v0.15.0` → `v0.16.0`（macOS `27.3` `26C62` → `27.3.1` `26C91`）完成电脑端不重装保留数据升级实机验证（`boot_a: unchanged`，四步原子替换 `20.1 GiB` System/Preboot 卷并读回校验通过，写入 `UniXNU.efi` 触摸菜单与 `EFI/DARWIN/scan/`，用时约 34 分钟，Data 卷与 `boot_a` 零写入） |
| `v1.0.0` 实机升级 | 已于 `v0.16.0` → `v1.0.0` 完成**平板端免构建快速保留数据升级**实机验证（`fastboot boot` 上游 `v1.0.0` `installer.img` 后在触控界面选择更新；支持在 Wi‑Fi 屏填写局域网 HTTP 代理加速，约数分钟完成并正常进入桌面，个人数据、账户与应用全部保留） |
| `v1.1.0` 实机升级 | 维护者于 2026-12-31 确认 OPD2409 已在平板完成升级；未另行验证全新安装或每项新增功能。 |
| 历史验证里程碑 | 已于 `v0.10.0` ~ `v1.0.0` 完成全链路实机验证，OPD2409 现为上游 `v1.0.0` 正式支持型号 |

### 系统能力概览（同步上游 `v1.1.0`，上游功能不等于本仓逐项实测）

✅ 支持　🟡 部分支持　❌ 暂不支持

| 状态 | 功能 | 说明 |
| :---: | --- | --- |
| ✅ | 系统与升级 | 原生运行 **macOS 27.3.1（`26C91`）**；支持免构建平板端触控安装/更新（含跨 macOS 版本换系统卷与自定义账户）、A 槽启动成功标记、`macos_nvram` 启动守卫 |
| ✅ | 显示、外接与 USB-C | **USB-C 外接显示器**（最高 5K 60 Hz / 4K 120 Hz / 1440p 144 Hz + 音频、合盖外接）、**带供电扩展坞 + USB 3 + 充电并行**（修复 #13 复位）、**144 Hz 可选**（默认 120 Hz）、Display P3、无接缝缩放、夜览修复 |
| ✅ | 图形与性能 | **TurnipMetal 1.1.0 驱动（Metal 4）** + **桌面/长计算双硬件队列**（后台算 100 ms 桌面依然满帧）+ **OpenGL/OpenCL GPU 加速**（32 万三角形 2.9 → 410 fps）；内存复制 41 GB/s、顺序读 2.8 GB/s |
| ✅ | 输入、手写笔与菜单 | **桌面、锁屏及登录页共用屏幕键盘**（横屏分体）、**手写笔吸附自动蓝牙开启**（免终端命令，压感待完善 #655）、**启动菜单支持触摸点选**、键盘盖放大镜键短按 🌐 / 长按 fn |
| ✅ | 通信、睡眠与充电 | WCN7860 Wi‑Fi（WPA3-SAE、广播防漏包、**登录 Apple 账户下 AirDrop 免 6 位码**）、蓝牙秒开、**插电/定时/开盖唤醒**、80 W SUPERVOOC、接电脑 USB 充电提至 4.4 W |
| ✅ | 相机、安全与状态栏 | 前后双摄均为系统摄像头（不可同时使用）、独立状态栏应用 [ErhaiStatus](https://github.com/yzddmr6/ErhaiStatus)、XProtect 与文字识别恢复、软件保护 `SecureEnclave` 密钥、本机密码验证修复、屏蔽无效 macOS 在线更新红点 |
| 🟡 | 限制项 | 暂不支持 Apple 原生在线 macOS 系统更新、FileVault、iCloud 高级数据保护、x86 应用；屏幕共享高性能模式请选“标准”模式 |

---

## 本仓保留的 OPD2409 专属能力

相比直接克隆上游 `yzddmr6/onepluspad-2pro-macos`，本仓在不破坏上游 `v1.1.0` 预构建指纹的前提下保留了四项 OPPO Pad 4 Pro 专属增强：

1. **[`tools/install-opd2409`](tools/install-opd2409)（ColorOS 17 + Windows 兼容入口）**：
   - 在 ColorOS 17 原厂 ABL 对 Android v4 `boot-target.img` 执行 `fastboot boot` 报 `Invalid Parameter` 时，自动生成同源 Android v2 Stage 0 + UEFI 试跑镜像并完成 `macos_nvram` `(0, 0, 0, 0)` 启动健康检验（同时覆盖全新安装 `verify_boot_target` 与保留数据升级 `update_boot`）。
   - 将串口下载升级为 **512 KiB 分片 + 逐片 SHA-256 校验 + 最多 3 次重试 + 整包校验**，消除 Windows `usbser.sys` 接收 96 MiB `boot_a` 时的丢包。
2. **[`.gitattributes`](.gitattributes) 纯 `LF` 检出约束**：强制文本文件 `eol=lf`，避免在 Windows/WSL 下检出引入 `CRLF` 导致预构建指纹漂移或脚本执行异常。
3. **[`tests/installer/test_opd2409_port.py`](tests/installer/test_opd2409_port.py) 离线回归套件**：验证 `boards/erhai/board.toml` 中 `opd2409` 变体参数、`super_last_lba = 3643623`、`453474 MiB` 精确分区计划、跨机型拒绝保护、`tools/install-opd2409` 的 ColorOS 17 回退与分片下载，以及预构建组件指纹与上游完全一致。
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
- 上游官方完整文档（已涵盖 OPD2409）：[TurnipMetal 设计与实现](docs/METAL.md) · [安装、升级与恢复](docs/INSTALL.md) · [构建与电脑升级](docs/BUILD.md) · [常见问题](docs/FAQ.md) · [架构](docs/ARCHITECTURE.md)

---

## 致谢与许可

- 本项目同步自上游 [`yzddmr6/onepluspad-2pro-macos`](https://github.com/yzddmr6/onepluspad-2pro-macos)（`v1.1.0`），核心 XNU 补丁、TurnipMetal、原生驱动、UEFI/UniXNU 启动链与平板安装器框架均源自上游作者及其引用项目（UniXNU、Leo Zhang 的 UniXNU-xiaomipad8pro、Droid-VM、Mesa/Turnip、SunUEFI 等），完整来源与许可声明见 [NOTICE](NOTICE)。
- 原创代码采用 BSD-2-Clause-Patent，XNU 补丁采用 APSL-2.0，取自 Linux 的代码采用 GPL-2.0-only，Mesa/Turnip 补丁采用 MIT，项目图片采用 CC-BY-4.0。以各文件 SPDX 标识及 [LICENSES/](LICENSES/) 全文为准。本仓库仅发布源码，不提供也不分发任何构建产物与 Apple 二进制文件。

## 免责声明

<details>
<summary>下载、构建、安装或使用本项目，即表示你已阅读并同意以下条款（点击展开）</summary>

- 本项目为实验性社区适配版本，按“现状”提供，不附带任何明示或默示担保。
- 解锁 Bootloader、重新分区和安装第三方系统存在风险，可能导致数据丢失、设备无法启动或失去保修。请自行评估风险并在操作前完成完整备份。
- 在任何情况下，本项目维护者、上游作者及贡献者均不对因使用本项目导致的任何直接或间接损失承担责任。
- 本项目与 Apple、Qualcomm、OPPO、OnePlus 均无关联，也未获得其认可。macOS 是 Apple Inc. 的商标。本仓库不包含也不分发任何 Apple 二进制文件与 macOS 系统文件，所有 Apple 文件均由用户在本地自行合法获取并遵守其软件许可协议。

</details>
