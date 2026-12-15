# OPPO Pad 4 Pro（OPD2409）第一阶段只读硬件与构建环境审计报告

> **合规声明**：本文档仅包含公开硬件规格、只读审计状态、脱敏后的系统属性与通用固件 SHA-256 哈希；不包含任何设备完整序列号、蓝牙/Wi-Fi MAC、ECID、单机传感器校准（`persist`）、分区备份镜像或 Apple 闭源二进制文件。

---

## 1. 上游基线与适配仓库记录

| 项目 | 记录值 |
| --- | --- |
| 上游仓库 | `https://github.com/yzddmr6/onepluspad-2pro-macos` |
| 克隆时上游 `HEAD` | `5c7882b42bf1229ce285d9f3b685d128a2216b25`（`v0.10.1`，2026-12-14） |
| **选定移植基线 Tag** | **`v0.10.0`**（Tag 对象 `208fe91dbf9f2bd7594bfa1e300867b6b8d2f1a7`） |
| **`v0.10.0` 基线 Commit** | **`bd4b5fc7a9cb96b4747c803b15b872d5c0d80c92`**（`2026-12-14 10:22:57 +0800`，`docs: align public documentation and v0.10.0 changelog`） |
| 独立适配仓库 | `oppo-pad4pro-macos` |
| 独立适配分支 | `port/opd2409`（严格基于 `v0.10.0` 切出） |

---

## 2. 目标平板只读硬件与系统属性审计

本次在 Android 正常启动状态下通过只读 ADB 命令采集（未写入任何分区、未修改任何设置）：

### 2.1 设备标识与系统版本
| 属性 | 实测值 |
| --- | --- |
| 品牌 / 制造商 | `OPPO` |
| 机型（`ro.product.model`） | `OPD2409` |
| 设备代号（`ro.product.device`） | `OP615CL1` |
| **Project ID（`ro.boot.prjname` / `ro.separate.soft`）** | **`24924`** |
| SoC / 平台（`ro.soc.model` / `ro.board.platform`） | `SM8750P` / `sun`（`OPSM8750`） |
| 内核版本 | `Linux 6.6.118-android15-8-gc4127a25dcf3-ab15863337-4k`（4 KiB 页） |
| ColorOS 显示版本 | **`OPD2409_17.0.0.103(CN01)`**（**ColorOS 17 / Android 17**，`SDK 37`） |
| OTA 版本号（`ro.build.version.ota`） | `OPD2409_11.F.33_2330_202611050128`（2026-11-05） |
| `my_product` 版本 | `24924_1700_C.1.0.2026110423292840707800.8bbbdb78` |
| 安全补丁级别 | `2026-10-01` |
| 内存 / 存储规格 | 16 GB RAM（Android `free -h` 显示 15G 可见）/ 512 GB UFS（`/data` 可用 454G） |

### 2.2 引导链、AVB 与高危预警
| 属性 | 实测值 | 说明 |
| --- | --- | --- |
| 活动槽位（`ro.boot.slot_suffix`） | `_a` | 满足项目仅支持 A 槽的前提 |
| Bootloader 锁定状态（`ro.boot.flash.locked`） | `0` | Android 侧上报已解锁，**仍须在 bootloader `fastboot` 下通过 `fastboot getvar unlocked` 复核** |
| Verified Boot 状态（`ro.boot.verifiedbootstate`） | `orange` | 已解锁态典型标志 |
| VBMeta 状态（`ro.boot.vbmeta.device_state` / `veritymode`） | `unlocked` / `enforcing`（AVB 1.2 / 1.4） | 分区哈希树处于 `verified=2` 完整原厂态 |
| DTB / DTBO 索引 | `ro.boot.dtb_idx=6`, `ro.boot.dtbo_idx=0` | — |
| 物理启动设备 / USB 控制器 | `soc/1d84000.ufshc` / `a600000.dwc3` | 与 OPD2413 一致 |

> **关键高危预警（ColorOS 17 ABL 限制）**：
> 本机当前运行 **ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`）**。
> 上游 `CHANGELOG.md`（v0.8.1）及社区实机反馈明确指出：**ColorOS 17 的原厂 ABL 可能导致无法正常进入 bootloader `fastboot` 或拦截 `fastboot boot`**（社区成功运行 OPD2409 的实机报告 `issue #161 comment 7576176629` 使用了可进入 fastboot 的 ABL 环境）。
> 因此，进入第三阶段前**必须首先只读验证本机能否稳定进入 bootloader `fastboot` 及执行 `fastboot getvar`**，若被 ColorOS 17 ABL 拦截，应先评估官方降级回 ColorOS 15/16，详见 [RECOVERY_PLAN.md](RECOVERY_PLAN.md)。

### 2.3 内核命令行、设备树与板载芯片实测确认（含临时 Root 实测）
从 `/proc/cmdline`、`/sys/firmware/devicetree/base`、`/proc/modules`、`/proc/bus/input/devices` 及 `/sys/bus/i2c/devices/*/name` 实测确认：
- **Live DT `model`**：`Qualcomm Technologies, Inc. Sun MTP,erhai DVT`
- **Live DT `compatible`**：`qcom,sun-mtp`, `qcom,sun`, `qcom,sunp-mtp`, `qcom,sunp`, `qcom,mtp`
- **UFS 颗粒**：`SAMSUNG KLUFG4NHHB-F0G1`（rev `1700`，4096 B 逻辑/物理扇区）
- **显示面板**：`qcom,mdss_dsi_panel_XN242_P_D_A0024_vid`（PanelID `0x00C18000`），与 OPD2413 完全同款 **CSOT XN242 13.2 英寸 3392×2400 双 DSI 面板**，`splash_region` 位于 `0xfc800000` 长度 `0x2b00000`（与 `gop.toml` 100% 吻合）。
- **触控与手写笔**：`novatek,nf_nt36536`（`touchpanel` / `touchpanel_pen`），另有手写笔无线充电芯片 `12-0041: wls-charger-cps8601`。
- **背光控制器**：双路 KTZ8868（`10-0011: ktz8868-i2c-master`、`16-0011: ktz8868-i2c-salve`），`display_brightness_config_P_D.xml` 与 OPD2413 字节级一致。
- **快充与 USB-C**：双路电荷泵 `13-006f: sc8547a`、`11-006f: slave_vphy_sc8547`，USB-C SBU 切换 `14-000e: wcd939x-i2c`，PMIC GLINK `ucsi1`。
- **音频链路**：六颗智能功放（I2C-4 `0x34/0x35/0x36` 与 I2C-9 `0x34/0x35/0x36` 全部为 `aw882xx_smartpa`）+ `WCD939x` Codec（`ro.oplus.audio.odm.para=Erhai_20250606_V15`），`/odm/firmware/aw882xx_acf.bin` 与 OPD2413 字节级一致。
- **无线芯片**：`qca_cld3_peach_v2`（Qualcomm WCN7860 / Peach），6 项固件（`amss20.bin`、`phy_ucode20.elf`、`aux_ucode20.elf`、`qdss_trace_config_v2.cfg`、`bdwlan.elf`、`regdb.bin`）全部与 OPD2413 字节级一致。
- **物理按键与键盘盖**：`gpio-keys`、`pmic_pwrkey`、`pmic_resin`、`pogo_wakeup`、`init.svc.pogokey_board=running`。

---

## 3. UFS 6 LUN 无损 GPT 实测与 Live DTB 内存布局（Root 实测完成）

### 3.1 6 个 UFS LUN 精确几何（`lbs=4096`, `pbs=4096`，通过无损原始 GPT 解析）
| LUN | 总 4K 扇区数 | 容量（MiB） | `last_usable_lba` | 分区数 | 主要内容 |
| --- | ---: | ---: | ---: | ---: | --- |
| **`sda`（LUN 0）** | **`124,196,864`** | `485,144.00` | **`124,196,858`** | `15` | `ssd`..`super`(1–14) + `userdata`(15) |
| `sdb`（LUN 1） | `2,048` | `8.00` | `2,042` | `6` | `xbl_a`, `xbl_config_a`, `multiimg*_a`, `apdp` |
| `sdc`（LUN 2） | `2,048` | `8.00` | `2,042` | `6` | `xbl_b`, `xbl_config_b`, `multiimg*_b`, `apdpb`, `last_parti` |
| `sdd`（LUN 3） | `3,072` | `12.00` | `3,066` | `8` | `cdt`, `ddr`, `engineering_cdt_a/b`, `ocdt`, `dinfo` |
| `sde`（LUN 4） | `634,880` | `2,480.00` | `634,874` | `87` | `uefi_a/b`, `abl_a/b`, `boot_a/b`, `init_boot_a/b`, `vendor_boot_a/b`, `modem_a/b`, `dtbo_a/b`, `vbmeta_a/b` 等 |
| `sdf`（LUN 5） | `119,808` | `468.00` | `119,802` | `11` | `oplusreserve1..5`, `nonmodemst1..2`, `DRIVER`, `param` |

### 3.2 `sda`（LUN 0）实测精确 GPT 分区表（已 100% 匹配 `boards/opd2409/board.toml`）
| # | 分区名 | First LBA (4K) | Last LBA (4K) | 大小（Bytes） | Type GUID | 校验结果 |
| ---: | --- | ---: | ---: | ---: | --- | --- |
| 1 | `ssd` | `6` | `7` | `8,192` | `2C86E742-745E-4FDD-BFD8-B6A7AC638772` | 与 OPD2413 一致 |
| 2 | `persist` | `8` | `16391` | `67,108,864` | `6C95E238-E343-4BA8-B489-8681ED22AD0B` | 与 OPD2413 一致 |
| 3 | `misc` | `16392` | `16647` | `1,048,576` | `82ACC91F-357C-4A68-9C8F-689E1B1A23A1` | 与 OPD2413 一致 |
| 4 | `keystore` | `16648` | `16775` | `524,288` | `DE7D4029-0F5B-41C8-AE7E-F6C023A02B33` | 与 OPD2413 一致 |
| 5 | `frp` | `16776` | `16903` | `524,288` | `91B72D4D-71E0-4CBF-9B8E-236381CFF17A` | 与 OPD2413 一致 |
| 6 | `vbmeta_system_a` | `16904` | `16919` | `65,536` | `1344859D-3A6A-4C14-A316-9E696B3A5400` | 与 OPD2413 一致 |
| 7 | `vbmeta_system_b` | `16920` | `16935` | `65,536` | `FE3AB853-5B66-4D4A-BF85-8D90AF1C2C4A` | 与 OPD2413 一致 |
| 8 | `vbmeta_vendor_a` | `16936` | `16951` | `65,536` | `5A33B410-CD1F-4987-A6F3-1E6282A671D1` | 与 OPD2413 一致 |
| 9 | `vbmeta_vendor_b` | `16952` | `16967` | `65,536` | `FE3AB853-5B66-4D4A-BF85-8D90AF1C2C4A` | 与 OPD2413 一致 |
| 10 | `metadata` | `16968` | `33351` | `67,108,864` | `988A98C9-2910-4123-AAEC-1CF6B1BC28F9` | 与 OPD2413 一致 |
| 11 | `rawdump` | `33352` | `98887` | `268,435,456` | `66C9B323-F7FC-48B6-BF96-6F32E335A428` | 与 OPD2413 一致 |
| 12 | `splash_odm` | `98888` | `107243` | `34,226,176` | `0F067530-C185-41B8-AE6E-81FB2C3DD282` | 与 OPD2413 一致 |
| 13 | `hybridswap` | `107244` | `369387` | `1,073,741,824` | `19BD2752-DBDE-477E-AB4E-4E5F8246FFC1` | 与 OPD2413 一致 |
| **14** | **`super`** | `369388` | **`3643623`** | `13,411,270,656` | `89A12DE1-5E41-4CB3-8B4C-B1441EB5DA38` | **OPD2409 专属（比 OPD2413 大 26,038 扇区）** |
| **15** | **`userdata`** | **`3643624`** | `124196858` | `493,786,050,560` | `1B81E7E6-F50D-419B-A739-2AEEF8DA3335` | **OPD2409 专属起点** |

### 3.3 关键引导分区尺寸与 AVB 状态（Root 实测）
| 分区 | 精确字节数 | 说明 |
| --- | ---: | --- |
| `boot_a` / `boot_b` | `100,663,296`（`0x6000000` = 96 MiB） | 与 `board.toml` `boot_bytes` 一致；`boot_a` 尾 64 B 确认携带 `AVBf` footer |
| `init_boot_a` | `8,388,608`（8 MiB） | 原厂状态 |
| `vendor_boot_a` | `100,663,296`（96 MiB） | 原厂状态 |
| `abl_a` / `abl_b` | `1,048,576`（1 MiB） | A/B 槽 SHA-256 完全相同 |
| `uefi_a` / `uefi_b` | `5,242,880`（5 MiB） | 提取出 `SecParti.cfg`（4984 B）与 OPD2413 C.34 **100% 字节一致** |
| `dtbo_a` / `vbmeta_a` | `25,165,824` / `65,536` | 原厂状态 |

### 3.4 Live DTB 与内存授权图（已导出至仓外私有目录并经 `tools/erhai-memory.py` 验证）
- 无损导出 `/sys/firmware/fdt`：`1,610,171` 字节（魔数 `0xd00dfeed`，SHA-256 传输校验一致），存放在仓外私有路径（绝不入库）。
- 物理 DDR Banks（总计 **16.00 GiB**）：`[0x80000000, 0x100000000]`、`[0x880000000, 0xa00000000]`、`[0xa00000000, 0xc00000000]`。
- `tools/erhai-memory.py` 解析结果：高位 `main` 可用 **`13.82 GiB`**，低位 `outside` 可用 **`1475.21 MiB`**；已自动避让 `splash_region@fc800000`、`gunyah_hyp_region@80000000`（`0x1200000`）、`gunyah_hyp_region1@bd930000`（`0x800000`）、`device_info_mem@a4f00000`（`0x8000`）、`botloader_mem@81ce4000`（`0x10000`）与 `ramoops@afff00000`（`0x100000`）。

### 3.5 Bootloader `fastboot` 只读实测结果（已完成）
通过 `adb reboot bootloader` 于 10 秒内正常进入 bootloader `fastboot`，只读 `fastboot getvar` 实测全部通过：

| `fastboot getvar` 变量 | 实测值 | 核验结论 |
| --- | --- | --- |
| `product` / `variant` | `sun` / `SM8 UFS` | 符合 SM8750 UFS 平台 |
| **`unlocked`** | **`yes`** | Bootloader 确认为解锁态 |
| **`current-slot`** | **`a`** | 满足活动槽 A 要求（`slot-count: 2`, `has-slot:boot: yes`） |
| **`is-userspace`** | **`no`** | 确认为真正的 bootloader fastboot（非 `fastbootd`） |
| `partition-size:boot_a` | `0x6000000`（`100,663,296 B`） | 与 Root 实测及 `board.toml` 一致 |
| `partition-size:super` | `0x31F5FC000`（`13,411,270,656 B`） | 与 Root GPT `369388..3643623` 字节级一致 |
| `partition-size:userdata` | `0x72F7F13000`（`493,786,050,560 B`） | 与 Root GPT `3643624..124196858` 字节级一致 |
| `max-download-size` | `805306368`（768 MiB） | 满足安装器 `-S 256M` 分片要求 |

> **说明**：本机 ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`）已实测**可正常进入 bootloader `fastboot` 并响应 `getvar`**；下一步（第三阶段 Step 3.4）还需通过零写入 `fastboot boot installer.img` 验证 ABL 是否放行临时内存启动内核。

---

## 4. 本机构建主机与 WSL2 环境审计

| 检查项 | 实测结果 | 达标评估与处理建议 |
| --- | --- | --- |
| 宿主机 CPU | Intel Core i3-12100F（4 核 8 线程），WSL2 可见 `8` 核 | **满足最低要求**（Docker 构建容器要求 `>= 8` CPU） |
| 宿主机内存 | 15.82 GiB 物理内存；WSL2 当前仅分配 `7.7 GiB` + `2.0 GiB Swap` | **需调优**：建议在 `%USERPROFILE%\.wslconfig` 设置 `memory=12GB`、`swap=16GB` 以满足容器 `--memory=14g` |
| 磁盘空闲空间 | C 盘 `82.28 GB`、D 盘 `19.52 GB`、**E 盘 `583.34 GB`**、F 盘 `72.79 GB` | **注意**：完整构建需约 `110 GB`（inputs ~40 GB + build ~70 GB），C 盘不足；建议将 WSL2 `ext4.vhdx` 迁移至 **E 盘** 或在 E 盘建 ext4 虚拟盘挂载 |
| WSL2 发行版与内核 | `Ubuntu-24.04`（WSL 2），`Linux 6.6.87.2-microsoft-standard-WSL2 x86_64` | **满足** |
| `/dev/kvm` 虚拟化 | **`crw-rw---- 1 root kvm 10, 232`**（存在且可用） | **已配置**：当前用户已加入 `docker,kvm,dialout` 组 |
| Docker | WSL2 原生 **`docker.io 29.1.3`** | **已就绪**：已构建并缓存 `gunyahvm-macos-kit-build:1a685a24600754c0` |
| `usbipd-win` | **`usbipd-win 5.3.0`** | **已安装**：因宿主机存在 `UsbDk` 过滤器，fastboot（`18d1:d00d`）需 `bind --force`；USB ACM（`1d6b:0104`）建议由 Windows 原生 `usbser.sys` 桥接至 WSL2 PTY |
| Python 版本 | WSL2 内 `Python 3.12.3` | **满足**（要求 `>= 3.12`） |
| WSL2 工具链 | 已补齐 `mtools`、`qemu-system-x86`、`gcc-13`、`fastboot`、`udev`、`usbutils` 及 udev 规则 | **已满足第三阶段与离线测试**（第四阶段全量构建前需按 `PORTING_PLAN.md` 将 WSL2 构建目录迁至 E 盘并调整 `.wslconfig` 内存） |

---

## 9. 第三阶段实机 RAM Installer 零写入探针审计（2026-12-14）

通过 `python3 tools/install inspect --board opd2409 --serial <SERIAL> --port /tmp/opd2409-acm --installer-image .../installer.img --memory-output .../ram-memory-e2e.json` 完成零写入端到端验证（退出码 `0`）：

| 验证项 | 实测值 | 结论 |
| --- | --- | --- |
| ColorOS 17 原厂 ABL `fastboot boot` | `Sending 'boot.img' (98304 KB) OKAY` → `Booting OKAY` | **放行通过**（无需降级或替换 `abl_a`） |
| 主线 Linux 内核 | `7.4.0-rc2-erhai-dev-g923afcd8b90b-ae18f84ce` | **正常启动** |
| 实机可用 RAM | `MemTotal: 15198892 kB`（16 GiB DDR 3 个 bank 全量识别） | **通过** |
| USB 控制器与看门狗 | `UDC=a600000.usb`、`WD=watchdog0`、ACM `1d6b:0104` | **通过** |
| 实时 DT 与 Project ID 绑定 | 主线共享 DTB `model="OnePlus Pad 2 Pro"` + ABL `oplusboot.prjname=24924` | **唯一绑定 `opd2409`** |
| UFS 6 LUN 与只读保护 | `sda`~`sdf` 全部 128 个分区及关键 `by-partlabel` 符号链接完整识别，`blockdev --getro /dev/sda` = `1` | **强制只读，零写入** |
| `sda` GPT 实机校验 | 14 个受保护分区（`super 369388..3643623`）与 `#15 userdata 3643624..124196858` 100% 匹配 | **判定 `stock` 通过** |
| RAM Live FDT 内存表（`ram-memory.json`） | `fdt` 大小 `1,387,525 B`；`main = 13.82 GiB`（`0x880000000..0xc00000000`，`excluded = 181.01 MiB / 3 holes`），`outside = 1113.75 MiB`（12 runs）；`memory_sha256 = 0da92c1d0daa0a8189e7aec4ac0aaef19801f34d391dd3731cda5d6b8944ac72` | **两次导出 SHA-256 完全一致；与 Android FDT `memory_sha256` 不同，第四阶段必须使用此表** |
| `reboot-bootloader` 退出 | PMIC SDAM2 `0x071:0x48` 生效，自动返回 `current-slot: a` 真 bootloader fastboot | **零写入闭环通过** |
