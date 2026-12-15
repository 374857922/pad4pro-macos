# OPPO Pad 4 Pro（OPD2409）备份、风控与救砖方案

本文档制定 `oppo-pad4pro-macos` 移植全周期的**安全红线、强制备份清单、ColorOS 17 ABL 风险预案、中断续跑与彻底恢复原厂 Android 流程**。

---

## 1. 绝对不可违反的安全红线

1. **严禁执行 `fastboot erase boot_a`**：SM8750 Erhai/OPD2409 的 ABL 在 `boot_a` 缺少有效 AVB footer 时会拒绝 `fastboot boot`，导致恢复链路卡死。
2. **严禁在 `fastbootd`（用户态 fastboot）下刷写或运行安装器**：必须在 bootloader `fastboot`（`fastboot getvar is-userspace` 返回 `no`）下操作。
3. **严禁直接使用 OPD2413（`erhai`）的分区参数、安装包或刷机指令刷写 OPD2409**：`super` 结束扇区与 `userdata` 起点不同（OPD2413 `3617585/3617586` vs OPD2409 参考 `3643623/3643624`），混刷会直接破坏 `super` 尾部导致原厂 Android 无法启动。
4. **严禁手动使用 `sgdisk` 改盘或手工将 `disk.img` 直接刷入 `macos` 分区**。
5. **严禁未经用户明确授权写入 `xbl`、`abl`、`tz`、`hyp`、`devcfg`、`uefi`、`super`、`persist`、`GPT` 等关键分区**，也禁止自动重新锁定 Bootloader（**重新锁定 BL 在非原厂分区/镜像下必变硬砖**）。
6. **严禁跳过只读预览（不带 `--erase-android` / `--execute`）直接执行写盘操作**。
7. **严禁向 GitHub 上传任何私有或敏感数据**：包括但不限于 `--work/backup/`、`--work/identity/`、`erhai-sensors.pack`、`live.dtb`、`erhai-memory.json`、原厂分区镜像、序列号、MAC/蓝牙地址、Apple SDK/KDK 与构建产物。

---

## 2. 动盘前强制备份清单（存于仓外独立私有目录）

在任何会写入存储的操作之前，必须在仓库外部建立独立的只读归档目录（例如 `E:\OPD2409-Private-Backup\`，建议额外冷备一份到移动硬盘/U盘）：

### 2.1 通过临时 Root 预先采集的全量静态备份（动盘前强烈建议）
1. **6 个 UFS LUN 原始 GPT 备份**：`sda`、`sdb`、`sdc`、`sdd`、`sde`、`sdf` 的 `sgdisk --backup` 文件及完整 `sgdisk --print` / `--info` 文本记录。
2. **原厂启动三件套（A 槽与 B 槽）**：
   - `boot_a.img`, `init_boot_a.img`, `vendor_boot_a.img`
   - `boot_b.img`, `init_boot_b.img`, `vendor_boot_b.img`
3. **原厂底层引导与设备树镜像（只读备份，用于极端情况比对与救砖）**：
   - `abl_a.img`, `abl_b.img`, `uefi_a.img`, `uefi_b.img`, `dtbo_a.img`, `vbmeta_a.img`, `vbmeta_system_a.img`, `vbmeta_vendor_a.img`。
4. **不可再生单机校准与标识分区（最高优先级冷备，绝不外泄）**：
   - `persist.img`（传感器校准与注册表）、`ocdt.img`、`param.img`、`oplusreserve1..5`（按需只读归档）。
5. **对应版本官方 ColorOS 全量刷机包**：
   - 保留当前版本（`OPD2409_11.F.33` / `17.0.0.103`）以及目标可用版本（ColorOS 15/16）的官方全量包与校验值。

### 2.2 安装器自动生成的事务备份（`--work/backup/`）
`tools/install` 在写入前会自动备份并做 SHA-256 校验：
- `--work/backup/gpt.bin`（`sda` 原始 GPT 二进制备份）
- `--work/backup/table.txt`（原始 `sgdisk` 文本与设备校验记录）
- `--work/backup/android/{boot_a,init_boot_a,vendor_boot_a}.img`
- `--work/backup/backup.json`（绑定本机序列号、`disk_guid` 与各文件 SHA-256）

> **硬性规范**：每次安装/升级必须使用**新的 `--work` 目录**，**绝对不要覆盖或删除首次安装生成的 `--work/backup/` 目录**。

---

## 3. ColorOS 17 ABL 限制专项预案

本机实测为 **ColorOS 17（`OPD2409_17.0.0.103(CN01)` / `OPD2409_11.F.33`）**。
- **已知风险**：上游文档明确提示 ColorOS 17 升级了 ABL，可能禁用或拦截 bootloader `fastboot` / `fastboot boot`。
- **判定方法（第三阶段 Step 3.2）**：在未做任何写盘前，只读测试进入 bootloader `fastboot` 及 `fastboot boot installer.img`。
- **应对策略（按安全性从高到低）**：
  1. **首选（最安全）**：若 ColorOS 17 原厂 ABL 拦截 fastboot，先按 OPPO 官方降级工具/官方 ColorOS 15/16 全量包完整降级回已知支持 `fastboot boot` 的正式版系统，降级后**重新执行第一阶段 GPT 与 live FDT 审计**（不同 ColorOS 大版本的 `super` 大小可能不同！）。
  2. **备选（高风险，仅限明确理解风险且已完整备份原厂 `abl_a`/`abl_b` 的开发者）**：绝不盲刷来源不明的工程 ABL；如确需评估，必须在用户明确授权并持有完整原厂 `abl_a`/`abl_b` 备份及 9008 兜底方案的前提下单独评审。

---

## 4. 故障分级与标准救砖流程

### 场景 A：第三阶段 `fastboot boot installer.img` 卡死、黑屏或无串口响应
- **影响面**：**零写入**（硬盘分区表和 `boot_a` 完全未改动）。
- **处理步骤**：
  1. 长按电源键约 10–15 秒强制重启；或等待 RAM installer 看门狗（30 秒 Gunyah 看门狗 / 900 秒会话超时）自动复位。
  2. 平板将自动回到原厂 Android，数据零损失。

### 场景 B：安装写盘前失败（GPT 未改，但 `boot_a` 已停泊 RAM installer）
- **特征**：重启后停在 RAM installer 或 fastboot，GPT 未被修改。
- **处理步骤**：
  1. 进 bootloader fastboot，确认 `fastboot getvar current-slot` 为 `a`。
  2. 用首次备份刷回原厂 `boot_a`（切忌先 `erase`）：
     ```sh
     fastboot -s <SERIAL> flash boot_a /path/to/private-install/backup/current/boot_a.img
     fastboot -s <SERIAL> reboot
     ```

### 场景 C：改完 GPT 后传输/刷写中途断开
- **特征**：终端已提示改写 GPT 成功，随后因数据线松动或主机休眠中断。
- **处理步骤**：
  1. **严禁重跑 `tools/install`**，也不要更换 `--work` 目录。
  2. 进 bootloader fastboot，使用**完全相同的 `--board opd2409`、`--bundle` 和 `--work`** 运行续跑：
     ```sh
     python3 tools/install resume \
       --board opd2409 \
       --serial <SERIAL> \
       --bundle /path/to/build/bundle-android-macos \
       --work /path/to/private-install \
       --erase-android
     ```

### 场景 D：已安装完成但 macOS 启动失败或升级后异常
- **自动回退**：连续启动失败会触发 PMIC SDAM2 启动守卫，自动回退 `.PREV` 载荷或停留在 UniXNU 图形菜单，按音量键可切换回 Android 或 `Fastboot`。
- **手动回退**：进 bootloader fastboot，使用旧版可用安装包执行 `tools/install update --board opd2409 ... --execute`。

### 场景 E：彻底退回原厂 Android（还原分区表与原厂启动分区）
- **前提**：保持 Bootloader 解锁状态，使用首次安装保留的完整 `--work/backup` 与 `installer.img`。
- **第 1 步（只读预览）**：
  ```sh
  python3 tools/install restore-android \
    --board opd2409 \
    --serial <SERIAL> \
    --installer-image /path/to/installer.img \
    --backup /path/to/private-install/backup
  ```
- **第 2 步（确认无误后执行，将擦除 `userdata` 与 `metadata` 并恢复原始 GPT 与三件套）**：
  ```sh
  python3 tools/install restore-android \
    --board opd2409 \
    --serial <SERIAL> \
    --installer-image /path/to/installer.img \
    --backup /path/to/private-install/backup \
    --erase-android
  ```

### 场景 F：极端不可启动（无法进入 bootloader fastboot）
- 若误刷底层引导链（XBL/ABL）导致黑砖，仅能通过高通 EDL（9008）模式配合对应机型的官方线刷救砖工具/售后恢复。**遵循本方案“绝不触碰 XBL/ABL/UEFI 原厂分区、绝不回锁 BL、绝不 `erase boot_a`”原则，正常移植流程不会触发此场景。**

---

## 5. 发布与 Git 脱敏检查清单

每次提交代码或准备推送 GitHub 前，必须核对：
- [ ] `git status` 中不含任何 `.img`、`.dtb`、`.bin`（非上游锁定的公开源码）、`backup/`、`identity/`、`erhai-memory.json`、`erhai-sensors.pack`。
- [ ] 任何日志与文档中不出现真实设备序列号、Wi-Fi/BT MAC、ECID、IMEI 或个人绝对路径凭据。
- [ ] 所有新增板级配置与测试均在 `port/opd2409` 分支离线单测全绿通过。
