# OPPO Pad 4 Pro（OPD2409）独立移植推进计划与第三阶段临时启动验证方案

本项目 `oppo-pad4pro-macos` 基于上游 `yzddmr6/onepluspad-2pro-macos` **`v0.10.0`（commit `bd4b5fc7a9cb96b4747c803b15b872d5c0d80c92`）**，在独立分支 `port/opd2409` 上构建面向 OPPO Pad 4 Pro（`OPD2409` / `OP615CL1`，Project ID `24924`）的独立板级适配与验证体系。

---

## 1. 当前阶段完成状态

### 第一阶段：只读硬件审计（100% 全部完成）
- [x] 记录上游 `HEAD` 与 `v0.10.0` 基线 commit，创建独立仓库 `oppo-pad4pro-macos` 与分支 `port/opd2409`。
- [x] 读取实机系统属性、ColorOS 版本（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`）、活动槽（`_a`）、Bootloader/AVB 状态、Live DT `model`（`Qualcomm Technologies, Inc. Sun MTP,erhai DVT`）、板载 I2C 芯片（双 KTZ8868、双 SC8547A、六 AW882xx、WCD939x）。
- [x] 通过临时 Root 无损解析 6 个 UFS LUN（`sda`~`sdf`）精确 GPT 表，**100% 字节级验证 `boards/opd2409/board.toml` 的 14 个受保护分区、`super.last=3643623`、`userdata_first_lba=3643624` 与总扇区数 `124196864`**。
- [x] 通过临时 Root 无损导出 `/sys/firmware/fdt`（`1,610,171 B`）至仓外私有目录，经 `tools/erhai-memory.py` 成功生成本机专属 `erhai-memory.json`（16.00 GiB DDR，高位 13.82 GiB + 低位 1475.21 MiB）。
- [x] 完成全部 15 项板级与芯片固件/配置（含 `uefi_a` 内 `SecParti.cfg`）字节级 SHA-256 比对：13 项 100% 一致，确认 `gen80000_zap.mbn` 与 `vpu35_4v.mbn` 两项 PAS 签名 MBN 存在版本/签名哈希差异。
- [x] 完成本机 CPU、内存、磁盘、WSL2 `Ubuntu-24.04`、`/dev/kvm`、Docker、`usbipd-win` 与构建依赖审计。
- [x] 完成 bootloader `fastboot getvar` 只读实测：确认 ColorOS 17 ABL 可正常进入 bootloader `fastboot`，`unlocked=yes`、`current-slot=a`、`is-userspace=no`，`boot_a`/`super`/`userdata` 分区尺寸与 Root GPT 100% 吻合。

### 第二阶段：独立适配分支与离线测试（已完成）
- [x] 新增统一板级注册表 [tools/boards.py](tools/boards.py)，强制校验各板级 `project_ids` 互不重叠，提供 `Project ID ↔ 板级配置 ↔ 设备型号` 三重强绑定。
- [x] 保留上游 `boards/erhai/` 原样不动，新增独立板级目录 `boards/opd2409/`（`board.toml`、`opd2409.dts`、`gop.toml`、`PanelReset.h`）。
- [x] 解耦 `tools/installer/layout.py`、`tools/installer/main.py`、`tools/installer-pack`、`tools/installer-build`、`tools/build`、`tools/erhai-memory.py`、`tools/boot-build-kc.py`、`tools/fw-prepare-diagnostic.py`、`boot/menu/config.py` 以及 18 个 `tools/build-support/`、`image/`、`drivers/*/compile.py` 脚本中硬编码的 `boards/erhai/board.toml` 引用。
- [x] 全面保留全部原有保护机制：14 个受保护分区精确起止 LBA + Type GUID 校验、`userdata` 起始 LBA 校验、`memory_sha256` 校验、文件 SHA-256 校验、序列号校验、活动槽 A 与非 `fastbootd` 校验、只读预览门禁。
- [x] 新增离线验证套件 [tests/installer/test_opd2409_port.py](tests/installer/test_opd2409_port.py) 并通过回归验证（12/12 全绿；安装 `mtools` 后上游 `tests/installer/test_install.py` 48/48 全绿）。

### 第三阶段：零写入临时启动 RAM Installer 实机验证（100% 全部通过）
- [x] 在 WSL2 `Ubuntu-24.04` 完成 Docker `29.1.3`、`mtools`、`fastboot`、`udev` 规则与 `usbipd-win 5.3.0` 配置，成功构建纯 `LF` 版 OPD2409 专用 `installer.img`（`100,663,296 B`，带有效 AVB footer）。
- [x] 修复 Windows Git `CRLF` 检出导致 initramfs 脚本 `#!/bin/sh\r` 触发 `panic=10` 的跨平台缺陷（`.gitattributes` + `tools/installer-build` LF 规范化与 `runnable()` CRLF 硬拒门禁）。
- [x] 实机零写入通过完整端到端 CLI：`python3 tools/install inspect --board opd2409 --serial <SERIAL> --port /tmp/opd2409-acm --installer-image .../installer.img --memory-output .../ram-memory-e2e.json`（退出码 `0`）。
- [x] 确认主线 Linux 7.4.0 内核、16 GiB RAM、6 个 UFS LUN（15 个 `sda` 分区 + `RO=1` 只读保护）、USB ACM 串口、`oplusboot.prjname=24924`、`ram-memory.json` 无损导出（两次独立启动 SHA-256 完全一致，零漂移）以及 `reboot-bootloader` 返回 A 槽真 fastboot 全链路通过。

---

## 2. 第二阶段离线测试与容量计算实证

在 WSL2 `Ubuntu-24.04`（Python 3.12.3）下实测结果：

1. **OPD2409 独立适配测试（`python3 tests/installer/test_opd2409_port.py -v`）**：**12/12 全部通过（~1.07 s）**
   - 板级注册表隔离与 `project_ids` 无重叠校验：通过
   - `boards/opd2409/board.toml` 共享硬件段防漂移校验：通过
   - `unixnu.toml` 菜单标题绑定（`OPPO Pad 4 Pro` vs `OnePlus Pad 2 Pro`）：通过
   - `boot/installer/{init,server,device}` 纯 LF 换行回归校验：通过
   - OPD2409 四种布局与自定义 Android 分区规划（保留 1–14 受保护分区）：通过
   - 跨机型几何混刷拦截（OPD2413 表交 `opd2409` 拒绝、OPD2409 表交 `erhai` 拒绝、偏移 1 LBA 拒绝、篡改 GUID 拒绝）：通过
   - Project ID 与机型三重绑定（接受 `24924` + 原厂 DT `Sun MTP,erhai DVT` / 独立 DT `OPPO Pad 4 Pro` / 主线共享 `sm8750-erhai` DT `OnePlus Pad 2 Pro`；拒绝跨板 `24926`、拒绝未知 ID `24999`、拒绝缺失 ID、拒绝错误 DT 型号、拒绝序列号不匹配、拒绝无 `board` 字段的旧版 OPD2413 bundle、拒绝 `--board` 与 bundle 冲突）：通过
2. **上游 `erhai` 菜单与安装器核心回归测试**：
   - `boot/menu/test_config.py`：**6/6 全部通过**
   - `tests/installer/test_install.py`（安装 `mtools` 后复测）：**48/48 全部通过**（含 `test_installer_pack_native_stages_esp_for_macos_and_linux_layouts`、OPD2415 兼容与未知拒绝、内存表不匹配零写入拦截、GUID 校验、只读预览、恢复 Android）。
3. **512 GB 布局系统盘精确容量对照（`tools/installer-pack --board <id> --print-disk-size-mib`）**：

| 布局（`--layout`） | `erhai`（OPD2413） | `opd2409`（OPPO Pad 4 Pro） | 差值说明 |
| --- | --- | --- | --- |
| `macos` / `android-macos` | `453578 MiB` | **`453474 MiB`** | 少 104 MiB（因 `super` 大 ~101.7 MiB 并按 8 MiB 对齐） |
| `linux-macos` / `android-linux-macos` | `226273 MiB` | **`226225 MiB`** | 少 48 MiB（双系统对半平分） |

---

## 3. 第三阶段：临时启动验证方案（零写入，不改 GPT、不刷任何分区）

> **强制前提**：在完成本阶段全部 5 个门禁且全部通过之前，**绝不执行 `tools/install` 写入操作、不修改 GPT、不刷写 `boot_a` 或任何其他分区**。

### Step 3.1：主机环境准备（平板侧 Root 只读审计已全部完成）
1. **平板侧（已完成）**：`sda` GPT、`live.dtb`、`erhai-memory.json` 及全部固件比对均已实测落定（私有文件存于仓外 `oppo-pad4pro-private`）。
2. **宿主机侧（WSL2 构建与 USB 透传）**：
   - 将 WSL2 空间规划至 **E 盘**（至少预留 120 GB），在 `%USERPROFILE%\.wslconfig` 设置 `memory=12GB`、`swap=16GB`。
   - 在 WSL2 `Ubuntu-24.04` 安装依赖包、开启 Docker（非 rootless，支持 `SYS_ADMIN`/`SYS_PTRACE`/`seccomp=unconfined`），执行 `sudo usermod -aG kvm $USER`。
   - 在 Windows 安装 `usbipd-win`，测试 `usbipd list` 并绑定平板的 Fastboot 与 USB ACM 串口设备到 WSL2；在 WSL2 内安装 `tools/installer/70-onepluspad-2pro-macos-installer.rules`。

### Step 3.2：只读验证 ColorOS 17 Bootloader Fastboot 能力
1. 在用户明确确认后，手动重启平板进入 **bootloader `fastboot`**（**严禁进入 `fastbootd`**）。
2. 仅执行只读查询命令：
   ```sh
   fastboot devices
   fastboot getvar unlocked
   fastboot getvar current-slot
   fastboot getvar is-userspace
   fastboot getvar partition-size:boot_a
   ```
3. **门禁判定**：
   - 若因 **ColorOS 17 ABL 限制**无法进入 bootloader `fastboot`，或 `unlocked != yes` / `current-slot != a` / `is-userspace != no`，**立即终止推进**，切入 [RECOVERY_PLAN.md](RECOVERY_PLAN.md) 的降级回 ColorOS 15/16 评估流程。

### Step 3.3：仅构建 RAM Installer（无需 Apple SDK 即可先验证！）
`tools/installer-build` 仅依赖锁定 Ubuntu 包与发布版 Linux 内核/DTB，**不需要 Apple Xcode SDK/KDK**，可作为最低成本的硬件验证探针：
```sh
python3 tools/installer-build --board opd2409 \
  --inputs /path/to/private-inputs \
  --output /path/to/private-ram-installer
```
确认产物 `installer.img` 尾部带有效 AVB footer（`AVBf`）且大小等于 `boot_a`（96 MiB）。

### Step 3.4：只读 `fastboot boot` 临时启动 RAM Installer 实测结果（已完成，全绿通过）
> 注意：`fastboot boot` 仅将 `installer.img` 加载到内存运行，**未对 `boot_a` 或 UFS GPT 做任何写入**。

#### 排查与定因记录（2026-12-14）
1. **首轮探针现象与根因**：首轮 `fastboot boot` 屏幕已出现 Linux 控制台文字但 10 s 后重启回 Android；经核查 initramfs，确认根因为 Windows Git `core.autocrlf=true` 将 `boot/installer/{init,server,device}` 检出为 `CRLF`，导致 Linux 内核执行 `#!/bin/sh\r` 失败触发 `panic=10`。已在 `.gitattributes` 强制纯 `LF`，并在 `tools/installer-build` 增加 LF 规范化与 `runnable()` CRLF 硬拒门禁。
2. **主线共享 DTB 模型字符串发现**：主线 Linux 7.4.0 RAM installer 打包的是上游共享 `sm8750-oneplus-erhai.dtb`，其 `/proc/device-tree/model` 返回 `"OnePlus Pad 2 Pro"`（原厂 Android DT 返回 `"Qualcomm Technologies, Inc. Sun MTP,erhai DVT"`）。已在 `boards/opd2409/board.toml` 的 `model_exact` 中纳入该共享主线 DTB 模型，同时保持 `project_ids = ["24924"]` 与 14 分区受保护 GPT 表作为 OPD2409 与 OPD2413 之间的硬隔离门禁。
3. **Windows + WSL2 串口传输与 `UsbDk` 实测经验**：
   - 宿主机安装 `UsbDk` 时，`18d1:d00d`（fastboot）可通过 `usbipd bind --force` + `attach --wsl` 稳定工作；但对 `1d6b:0104`（USB ACM）执行 `usbipd bind --force` 会触发设备复位。
   - 采用 Windows 原生 `usbser.sys`（`FILE_FLAG_OVERLAPPED` 异步全双工读写）+ 本地 TCP → WSL2 PTY（`/tmp/opd2409-acm`）桥接，并在串口传输期间暂停 `usbipd list` 轮询，可实现 438 KB+ 无损高速通信。
4. **关键内存表差异发现（对第四阶段构建至关重要）**：
   - 主线 RAM installer 实机 `/sys/firmware/fdt`（`1,387,525 B`）生成的 `ram-memory.json`（`memory_sha256 = 0da92c1d0daa0a8189e7aec4ac0aaef19801f34d391dd3731cda5d6b8944ac72`）与第一阶段 Android 原厂 `/sys/firmware/fdt` 生成的 `erhai-memory.json`（`memory_sha256 = 5b0af04f5ea202e70b220c912b8ad60b9552f635d5d9af9c2c3a4acb3889c60f`）在高位主内存（`13.82 GiB`，3 个排除孔洞共 `181.01 MiB`）与 16 GiB DDR banks 上完全一致，但低位 4 GiB 内保留区不同（`outside = 1113.75 MiB` vs `1475.21 MiB`）。
   - 两次独立重启实机通过 `tools/install inspect` 导出的 `ram-memory.json` 文件 SHA-256 完全一致（`b900e759...`，零漂移）。
   - **第四阶段构建 `tools/build bundle` 时，必须传入 RAM installer 导出的 `ram-memory.json` 作为 `--memory-map`（或放入 `--inputs/erhai-memory.json`）**，否则正式安装时的 `check_memory()` 会因 `memory_sha256` 不匹配而拒绝写入。

#### 最终端到端只读实测结果（全部通过，退出码 `0`）
- **执行命令**：`python3 tools/install inspect --board opd2409 --serial <SERIAL> --port /tmp/opd2409-acm --installer-image .../installer.img --memory-output .../ram-memory-e2e.json`
- **实测结果**：
  - 前置 fastboot 核验：`current-slot: a`、`is-userspace: no`、`unlocked: yes`（ColorOS 17 原厂 ABL 放行 `fastboot boot`，**当前无需降级 ColorOS 或替换 `abl_a`**）。
  - 主线 Linux 内核：`Linux version 7.4.0-rc2-erhai-dev-g923afcd8b90b-ae18f84ce`，`MemTotal: 15198892 kB`（16 GiB RAM 全量识别），`UDC=a600000.usb`，`WD=watchdog0`。
  - 存储与只读保护：`blockdev --getro /dev/sda` = `1`（强制只读），6 个 UFS LUN（`sda`~`sdf` 全部 128 个分区与 `by-partlabel` 符号链接）完整识别，`sda` 15 个分区（含 `#14 super = 369388..3643623`、`#15 userdata = 3643624..124196858`）通过 `validate(..., cfg=opd2409)` 判定为 `stock`。
  - 内存表导出与安全退出：无损保存 `ram-memory-e2e.json`，执行 `reboot-bootloader`（验证 PMIC SDAM2 `0x071:0x48` 生效），成功返回 `current-slot: a` 真 bootloader fastboot，输出 `Returned to fastboot without issuing storage write commands.`，退出码 `0`。

### Step 3.5：第三阶段放行判据（6/6 全部满足）
1. [x] `fastboot boot installer.img` 被 ColorOS 17 原厂 ABL 正常放行并启动。
2. [x] 主机通过 USB ACM 串口完成握手与无损全双工通信。
3. [x] `installer-device inspect` 返回的 `MODEL`、`oplusboot.prjname=24924`、`oplusboot.serialno` 与 `boards/opd2409/board.toml` 100% 匹配。
4. [x] `sgdisk --print /dev/sda` 与 14 个受保护分区及 `userdata` 起点通过 `validate(..., cfg=opd2409)` 零告警、零修改通过。
5. [x] 成功提取并保存本机私有 `ram-memory.json`（两次导出字节级一致），经 `tools/erhai-memory.py` 校验物理内存布局合法。
6. [x] 会话结束自动执行 `reboot-bootloader` 返回 A 槽 fastboot，全程零写入。

---

## 4. 第四阶段：实机全量构建、只读预览与双系统正式安装（已完成）

1. **前置冷备份与独立构建环境**：
   - 通过临时 Root 将原厂 6 个 UFS LUN GPT 与 26 个关键系统/底层/校准分区（含 A/B 槽 `boot`/`init_boot`/`vendor_boot`/`abl`/`uefi`/`dtbo`/`vbmeta`/`xbl` 及 `persist`/`misc`/`ocdt`/`param`）全量冷备至仓外独立存储并逐项核对 SHA-256。
   - 在独立外置 `ext4` 构建卷上配置 `12 GB RAM + 16 GB Swap`，通过 `tools/apple-sdk` 提取校验锁定版 `iPhoneOS26.5.sdk`、`MacOSX26.1.sdk` 与 `Kernel_Debug_Kit_26.5.2_build_25F84.dmg`，传入第三阶段实测 `ram-memory.json`。
2. **正式构建与 10/10 产物校验**：
   - `tools/build bundle --board opd2409 --layout android-macos --dry-run` 0 告警通过，正式构建生成 `bundle-android-macos`（`board="opd2409"`、`project_ids=["24924"]`、`disk_bytes=475,501,953,024`、`memory_sha256=0da92c1d...`、`15,410` Mach-O 切片 `0 missing`、`unixnu.toml` 标题 `OPPO Pad 4 Pro`），全部 10 项产物 SHA-256 校验通过。
3. **只读预览与正式双系统安装（实机通过）**：
   - 不带 `--erase-android` 的只读预览退出码 `0`，实时核验 `memory_sha256`、`Project ID=24924` 与 14 分区受保护前缀，零写入返回 fastboot。
   - 正式刷入阶段解决两项跨平台/ColorOS 17 实机问题并合并回代码仓：
     - [`tools/installer/transport.py`](tools/installer/transport.py) 升级为 **512 KiB 分片 + 逐片 SHA-256 校验下载**，确保 96 MiB `boot_a` / `vendor_boot_a` 在 Windows `usbser.sys` 下零丢包备份；
     - [`tools/installer/main.py`](tools/installer/main.py) 兼容 ColorOS 17 ABL 拒绝 v4 `fastboot boot`（`Invalid Parameter`）：自动以同份 `stage0.bin` + `uefi-esp.img` 构建匹配 v2 试跑镜像完成试跑验证。
   - 实机试跑完整进入 macOS 27.3 桌面并清零 PMIC SDAM2 守卫计数器 `(0, 0, 0, 0)`（`HEALTHY=True`），确认 8 核 CPU、Wi-Fi、USB NCM、PMIC 电源与按键驱动正常；随后写入双系统 v4 `boot-target.img` 至 `boot_a` 并通过 RAM installer 完成全量 96 MiB SHA-256 读回校验与冷启动开机。

## 5. 开发分支待观察事项

### BT-01 蓝牙串口发送队列接近满载时的写入等待

**状态**　暂缓。基于 `integration/oppo-dp` 的 `1a11156`，仅在主机上复现了就绪判定差异，尚无实机故障证据。保留现有驱动行为。

- [就绪判断](drivers/soc/bluetooth/Sm8750BtTtyState.h)在队列有空位时报告可写。[写入路径](drivers/soc/bluetooth/QbtTty.c)按最多 512 字节一块等待足够空间，出队后唤醒写入者。[实际队列容量](drivers/soc/bluetooth/qbt_transport.h)为 32768 字节。
- 主机模拟使用容量 4096、已占 4090、设备已打开且启动完成的条件。此时 `select(FWRITE)` 返回就绪。写入 4 字节可以继续，写入 16 字节时阻塞模式进入等待，非阻塞模式返回 `EAGAIN`。可写信号并不保证任意长度的写入都能立即完成。
- 有空安排专项测试，或收到音频断续、发送停滞、唤醒后异常或 CPU 占用过高的反馈时再排查。先记录提交号、配件、负载、复现步骤和时间点，确认实际客户端是否轮询写就绪。
- 届时用真实容量覆盖满队列、剩余 1、6、511、512 字节和出队唤醒，分别检查阻塞与非阻塞路径。实机对照持续音频播放和睡眠唤醒，关联队列峰值、等待时长、重试次数与症状。确认存在持续忙等、漏唤醒或数据异常后再评估修复。
