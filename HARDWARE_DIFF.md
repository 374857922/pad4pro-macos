# OPD2413 与 OPD2409 硬件差异及 GPU/WindowServer 修复审计报告

本文档逐项对比 **一加平板 2 Pro（OPD2413）** 与 **OPPO Pad 4 Pro（OPD2409）** 的硬件、固件、分区几何与引导标识差异，并核查上游 `v0.6.2`、`v0.7.3`、`v0.9.0`、`v0.10.0` 中涉及 Adreno 830 GPU 与 WindowServer 的核心修复在 `v0.10.0` 基线中的落地情况。

---

## 1. OPD2413 与 OPD2409 核心差异对比总表

| 维度 | 一加平板 2 Pro（OPD2413） | OPPO Pad 4 Pro（OPD2409） | 差异性质 | 适配处理方式 |
| --- | --- | --- | --- | --- |
| 产品名 / 代号 | `OnePlus Pad 2 Pro` / `OPD2413` | `OPPO Pad 4 Pro` / `OPD2409`（`OP615CL1`） | **不同** | 独立 `boards/opd2409/board.toml` 与 `opd2409.dts` |
| **Project ID** | `24926`（国内）/ `24976`（海外 OxygenOS） | **`24924`** | **硬性不同** | 通过 `tools/boards.py` 严格一对一绑定，禁止混刷 |
| **Live DT `model`** | `OnePlus Pad 2 Pro` 或含 `,erhai-` | `Qualcomm Technologies, Inc. Sun MTP,erhai DVT`（逗号后为 `,erhai ` 空格） | **格式不同** | 在 `boards/opd2409/board.toml` 声明 `model_exact` 与 `model_substrings = [",erhai ", ",erhai-"]` |
| SoC / CPU 簇 | Qualcomm SM8750P（`sun`），6E + 2P | Qualcomm SM8750P（`sun`），6E + 2P | **一致** | 复用通用 SM8750 驱动与 XNU 补丁 |
| 内存规格 | 12 GB / 16 GB（8 GB 不支持） | 16 GB（本机实测） | 仅验证 OPD2409 的 16 GB 机型 | 构建使用本机 RAM 安装器导出的内存表，存为 `erhai-memory.json`；安装前校验 `memory_sha256` |
| **UFS LUN 0 `super` 结束 LBA** | `3617585`（起 `369388`） | **实机 Root 确认为 `3643623`**（大 26,038 个 4K 扇区 ≈ 101.7 MiB） | **硬性不同** | 独立声明在 `boards/opd2409/board.toml`，**严禁复用 OPD2413 参数**（1–14 号受保护分区已逐一实测匹配） |
| **UFS LUN 0 `userdata` 起始 LBA** | `3617586` | **实机 Root 确认为 `3643624`** | **硬性不同** | 同上；安装器严格校验 `userdata` 起点及 1–14 号受保护分区，差 1 扇区即拒绝 |
| UFS LUN 0 总扇区数（512 GB） | `124196864`（4096 B/sector） | **实机 Root 确认为 `124196864`**（SAMSUNG `KLUFG4NHHB-F0G1`，`last_usable=124196858`） | **实测一致** | 如其他 UFS 颗粒厂商导致总扇区数不同，安装/构建仍可通过 `--disk-sectors` 精确匹配 |
| 显示面板 | CSOT XN242 3392×2400 120/144Hz 双 DSI | CSOT XN242（`XN242_P_D_A0024_vid`，PanelID `0x00C18000`） | **实测一致** | 复用 `[display]` 与 `gop.toml` |
| 触控芯片 | Novatek NT36536 | Novatek NT36536（`novatek,nf_nt36536`） | **实测一致** | 复用 `ErhaiTouch`（见第 2 节固件对比） |
| Wi-Fi / 蓝牙 | WCN7860（`peach`） | WCN7860（`qca_cld3_peach_v2`） | **实测一致** | 复用 `Sm8750Wifi` / `Sm8750Bluetooth` |
| 音频功放 / Codec | AW88261 六扬声器 + WCD9390 双麦 | AW88261 + WCD939x（`Erhai_20250606_V15`） | **实测一致** | 复用 `ErhaiAudio` / `ErhaiAdsp` |
| 背光 / 充电 / 键盘盖 | 双 KTZ8868 / SC8547A / Pogo UART 键盘盖 | **实机 Root I2C 确认**：双 `KTZ8868`（`0x11`）、双 `SC8547A`（`0x6f`）、六 `AW882xx`（`0x34..0x36`×2）、`WCD939x`（`0x0e`） | **实测一致** | 复用板级驱动与寄存器映射 |
| `reserved-memory` 节点 | 43 项固定物理保留基址 | **无损 live DTB 实测验证**：41 项完全一致，`gunyah-hyp` 合并为 `0x1200000`，另多出 `gunyah_hyp_region1@bd930000`、`device_info_mem@a4f00000`、`botloader_mem@81ce4000` | **已由 `erhai-memory.py` 自动避让** | 已生成本机私有 `erhai-memory.json`（高位 13.82 GiB + 低位 1475.21 MiB） |
| Bootloader ABL 版本 | 推荐 ColorOS 15/16（C.34） | **本机为 ColorOS 17（`OPD2409_11.F.33`）** | **高风险差异** | 必须先验证 fastboot 可用性，必要时降级至 ColorOS 15/16 |

---

## 2. 实机全量原厂固件字节级 SHA-256 比对（OPD2409 ColorOS 17 Root 实测 vs OPD2413 C.34）

| 固件组件 | OPD2413 锁文件（`pins/*.lock.toml`） | OPD2409 本机实测路径与结果 | 结论 |
| --- | --- | --- | --- |
| `SecParti.cfg`（UEFI） | `4984 B`, `6970a330bd67...` | 提取自本机 `uefi_a` (`4984 B`, `6970a330bd67...`) | **100% 字节一致** |
| `Adreno830/gen80000_aqe.fw` | `25340 B`, `f04cb97e1e62...` | `/vendor/firmware/gen80000_aqe.fw` (`25340 B`, `f04cb97e1e62...`) | **100% 字节一致** |
| `Adreno830/gen80000_gmu.bin` | `88896 B`, `1ad8175e6cd0...` | `/vendor/firmware/gen80000_gmu.bin` (`88896 B`, `1ad8175e6cd0...`) | **100% 字节一致** |
| `Adreno830/gen80000_sqe.fw` | `111892 B`, `9c8f009bea11...` | `/vendor/firmware/gen80000_sqe.fw` (`111892 B`, `9c8f009bea11...`) | **100% 字节一致** |
| **`Adreno830/gen80000_zap.mbn`** | `12088 B`, `06ae284fff4c...` | `/vendor/firmware/gen80000_zap.mbn` (`12088 B`, **`c67fa4d6c783...`**) | **大小一致，签名/哈希不同（PAS 防回滚重点观察项）** |
| **`Sm8750Video/vpu35_4v.mbn`** | `2417352 B`, `4fbe0a970944...` | `/vendor/firmware/vpu35_4v.mbn` (`2417352 B`, **`29e07ac676c6...`**) | **大小一致，签名/哈希不同（PAS 防回滚重点观察项）** |
| `WCN7860/amss20.bin` | `6840384 B`, `f89a5348a407...` | `/vendor/firmware_mnt/image/peach/amss20.bin` (`6840384 B`, `f89a5348a407...`) | **100% 字节一致** |
| `WCN7860/phy_ucode20.elf` | `290816 B`, `fbe4ea920c38...` | `/vendor/firmware_mnt/image/peach/phy_ucode20.elf` (`290816 B`, `fbe4ea920c38...`) | **100% 字节一致** |
| `WCN7860/aux_ucode20.elf` | `61440 B`, `5360d1b26c3b...` | `/vendor/firmware_mnt/image/peach/aux_ucode20.elf` (`61440 B`, `5360d1b26c3b...`) | **100% 字节一致** |
| `WCN7860/qdss_trace_config_v2.cfg` | `6241 B`, `17a855ff7665...` | `/vendor/firmware_mnt/image/peach/qdss_trace_config_v2.cfg` (`6241 B`, `17a855ff7665...`) | **100% 字节一致** |
| `WCN7860/bdwlan.elf` | `125264 B`, `5cbfe14329b1...` | `/odm/etc/wifi/peach/bdwlan.elf` (`125264 B`, `5cbfe14329b1...`) | **100% 字节一致** |
| `WCN7860/regdb.bin` | `24278 B`, `3e6136068496...` | `/odm/etc/wifi/peach/regdb.bin` (`24278 B`, `3e6136068496...`) | **100% 字节一致** |
| `novatek/nt36536-xn242.bin` | `258048 B`, `3e3596895975...` | `/odm/firmware/tp/24924/FW_NT36536_HUAXING_FAE.img` (`258048 B`, `3e3596895975...`) | **100% 字节一致**（同目录另含 ColorOS 17 新版 `FW_NT36536_HUAXING.img` `258256 B`） |
| `audio/aw88261_acf.bin` | `4976 B`, `97ae5a34df87...` | `/odm/firmware/aw882xx_acf.bin` (`4976 B`, `97ae5a34df87...`) | **100% 字节一致** |
| `display_brightness_config_P_D.xml` | `118323 B`, `b1e3f25d513c...` | `/my_product/vendor/etc/display_brightness_config_P_D.xml` (`118323 B`, `b1e3f25d513c...`) | **100% 字节一致** |

> **关键结论**：全部 15 项板级与芯片固件/配置中，**13 项与 OPD2413 C.34 100% 字节级一致（含 `uefi_a` 内的 `SecParti.cfg`、全部 6 项 WCN7860 固件、Adreno GMU/SQE/AQE、NT36536 触控、AW88261 功放与 KTZ8868 背光曲线）**；仅 `gen80000_zap.mbn` 与 `vpu35_4v.mbn` 两项 TrustZone PAS 鉴权 MBN 文件哈希不同（字节长度完全一致），在 ColorOS 17 上首次引导 macOS 时需重点观察 GPU ZAP 与 Iris VPU PAS 鉴权日志是否涉及防回滚版本校验。

---

## 3. `reserved-memory` 节点核对

在实机 `/proc/device-tree/reserved-memory/` 中列出的全部关键物理保留区域基址与 `boards/erhai/board.toml`（`[sensors].reserved`）完全对应：
- `gunyah_hyp_region@80000000`, `cpucp_pdp_region@81200000`, `xbl_dtlog_region@81a00000`, `aop_image_region@81c00000`, `aop_cmd_db_region@81c60000`, `aop_tme_uefi_merged_region@81c80000`, `smem_region@81d00000`, `pdp_ns_shared_region@81f00000`, `cpucp_scandump_region@82000000`, `adsp_mhi_region@82380000`, `soccp_sdi_region@823a0000`, `pmic_minii_dump_region@823e0000`, `pvm_fw_region@824a0000`, `global_sync_region@82600000`, `tz_stat_region@82700000`, `qdss_apps_region@82800000`, `dsm_partition_1_region@84a00000`, `dsm_partition_2_region@89300000`, `mpss_region@8ba00000`, `q6_mpss_dtb_region@9b000000`, `ipa_fw_region@9b080000`, `ipa_gsi_region@9b090000`, `gpu_microcode_region@9b09a000`, `spss_region_region@9b0a0000`, `spu_secure_shared_memory_region@9b280000`, `spu_secure_shared_memory_region@9b2c0000`, `camera_region@9b300000`, `camera_2_region@9bb00000`, `video_region@9c300000`, `cvp_region@9cb00000`, `cdsp_region@9d200000`, `q6_cdsp_dtb_region@9eb00000`, `soccp_region@9ec00000`, `q6_adsp_dtb_region@9ed80000`, `adspslpi_region@9ee00000`, `xbl_ramdump_region@b8000000`, `tz_merged_region@d8000000`, `trust_ui_vm_region@f3800000`, `oem_vm_region@f7c00000`, `llcc_lpi_region@ff800000`, `ramoops-region`, `lost_reg_mem`, `lost_reg_mem2`。
- **额外发现的 ColorOS 17 新增/动态保留节点**：`gunyah_hyp_region1@bd930000`、`botloader_mem@0x81CE4000`、`device_info_mem@0xA4F00000`。这些节点来自早期 Android 原厂环境的只读审计，不是构建输入。实机对比发现 Android live FDT 与 RAM 安装器的低位保留区不同；正式构建须采用本机 RAM 安装器导出的内存表，存为 `erhai-memory.json`，不要用 Android live FDT 或其他设备的内存表替代。见 [OPD2409 安装入口](README.md#构建与安装)。

---

## 4. `v0.6.2` / `v0.7.3` / `v0.9.0` / `v0.10.0` GPU 与 WindowServer 修复核查

社区 OPD2409 实机报告（`issue #91` 与 `issue #161 comment 7576176629`）分别在早期 `v0.5.0` 和 `v0.7.1` 上暴露了两大图形问题。核查我们锁定的 **`v0.10.0` 基线（`bd4b5fc7a9cb96b4747c803b15b872d5c0d80c92`）**，相关历史修复均已完整合入：

| 版本 | 对应问题与社区案例 | 核心修复机制（已确认存在于 `v0.10.0` 源码） | 对 OPD2409 的意义 |
| --- | --- | --- | --- |
| **`v0.6.2`** | **Issue #91（OPD2409 实机报告）**：120 Hz 面板下连续动画锁 30 fps，`NativeGopDisplay::swap_wait` 持续报 `0xe00002d5` | 修复 `NativeGopDisplay::swap_wait` 三缓冲时间线与 macOS 27.3 `IOMFBSwapRec` 偏移错位（`drivers/soc/display/SwapChainTimeline.h`）；GPU 分页 VM 物理页别名扫描升为 `O(N)` 稀疏索引；WindowServer 跨帧 `IOSurface` 导入缓存（256 MiB / 64 项上限）；默认启用 `idle_mode = 2`、`idle_ddr_level = 8` | 彻底解决 OPD2409 实机 30 fps 退避锁与 WindowServer 137% CPU 占用 |
| **`v0.7.3`** | 大窗口合成掉帧（77 fps）与 GPU 顶频 1100 MHz | 取消对 memoryless 附件与 framebuffer fetch 的强制 GMEM 偏好，回归 Turnip autotune 带宽评估（`userland/turnip/patches/0046-turnip-input-attachment-reads-in-bandwidth.patch` 等），全屏大窗口合成恢复 ~116 fps，GPU 帧时 8.3 ms → 2.9 ms | 大幅降低 WindowServer 合成负载与发热量 |
| **`v0.9.0`** | **Issue #161 comment 7576176629（OPD2409 实机）& Issue #196（OPD2413）**：WindowServer 触发 `watchdog: no progress` / UCHE 高位 FAR 后，虽 GPU 重启成功，但 Metal 报 `DeviceLost` 致 `MetalContext::StartComposite` `SIGABRT` 注销 | 重构 GPU 挂起单上下文恢复路径（`drivers/soc/gpu/Sm8750Gpu/adreno830/A830Recovery.cpp`、`userland/metal/patches/metal-failed-cb-runtime.patch`、`0017-turnip-cs-failed-stream-entries.patch`），复位跳过肇事任务后保留进程连接，WindowServer 继续合成不注销会话；全熔丝调频最高 1100 MHz + 事件驱动栅栏等待 | 直接化解社区 OPD2409 实机在 v0.7.1 上反复触发的 WindowServer `SIGABRT` + 180 秒看门狗复位循环 |
| **`v0.10.0`** | 指针移动拖累 120 Hz、16 GB 显存受限、着色器首启卡顿 | 新增 3392×2400 双路独立硬件光标平面（跨中缝零整屏重绘）；Turnip 持久化磁盘着色器缓存 + 局部重绘裁剪（`0053-turnip-tile-cull-render-area.patch`）；16 GB 机型分页显存上限由 7 GiB 放宽至 11 GiB（`board.toml` `mapped_cap_mib = 0` 自动按 75% RAM 缩放）；驱动与参数统一为 `Sm8750*` / `Erhai*` | 充分发挥 OPD2409 16 GB RAM 与 120 Hz 面板性能，作为移植基线最稳健 |

> **残余已知问题（来自 `v0.10.0` Release Notes）**：GPU 在合成时仍可能偶发挂起（约每 15 次开机 1 次，现已可自动恢复不注销会话）；如需同时获得 `v0.10.1` 的息屏续充、笔型兼容与 Metal 纹理越界修复，待 `v0.10.0` 移植验证通过后可按需 cherry-pick。
