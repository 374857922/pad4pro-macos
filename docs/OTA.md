<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPPO Pad 4 Pro 平板端在线升级（实验性）

[English](OTA.en.md)

本分支基于 [上游设计 #624](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/624) 和 [matyle 的 PR #639](https://github.com/yzddmr6/onepluspad-2pro-macos/pull/639)，另加本分支的发布签名和双安装环境。尚未实机验证。旧版安装器不会自动获得此功能。首次迁移需要用电脑启动带有发布公钥的新版安装器，并通过常规更新把它安装到 ESP。请提前备份，保留电脑和可用的旧镜像。

## 在平板上操作

适用于项目号 24924、OPD2409 分区布局、已装 macOS 的单系统或双系统。正在恢复中断安装时请先完成原操作。启动菜单最多显示四个系统入口，三系统布局暂不开放此功能。

1. 接通电源，开机进入「安装与更新」。点「检查新版本」只查正式版，点「含测试版」也会考虑 GitHub 预发布版。根据提示连接 Wi-Fi。
2. 查看目标版本，长按确认。此阶段只更新安装环境。下载时可暂停、继续或取消，磁盘写入阶段请勿断电。
3. 点「重启」，在启动菜单再次选「安装与更新」。单系统可在开机时按住音量键打开菜单。核对版本后选「更新到 N」并确认，才会执行[系统升级](INSTALL.md#升级)。不要选「全新安装」或「重装 macOS」。跨 macOS 版本有额外的连续空间要求。
4. 新安装器无法启动时，手动选 `Previous installer` 回到上一套安装环境，可重新检查并下载。此入口不能回滚 macOS。若菜单本身损坏仍需电脑恢复。

## 发布者配置

使用带 cryptography 的 Python。每个发布系列应使用同一把 Ed25519 发布密钥。私钥放在仓库、构建目录和分享目录之外，限制文件权限并离线备份。签名工具读取未加密 PEM。下面用已有私钥导出 32 字节公钥的十六进制表示，不会自动生成或上传密钥。

```sh
export ERHAI_OTA_PUBLIC_KEY="$(python3 - "$KEY" <<'PY'
from pathlib import Path
import sys
from cryptography.hazmat.primitives.serialization import load_pem_private_key, Encoding, PublicFormat
print(load_pem_private_key(Path(sys.argv[1]).read_bytes(), None).public_key().public_bytes(Encoding.Raw, PublicFormat.Raw).hex())
PY
)"
```

先按[源码构建说明](BUILD.md)准备 Linux 环境和输入。在构建前把仓库 VERSION 设为严格递增的三段版本号，例如 0.16.1。分别将 INPUTS、OUT、DIST 设为输入、构建输出和独立的发布目录。默认使用 374857922/pad4pro-macos 的 Releases。要在内网测试，在构建初版和后续版本之前都设置同一个 `ERHAI_OTA_MIRROR=http://192.168.33.10:8080`，用实际服务器地址替换示例。

```sh
tools/build prebuilt --inputs "$INPUTS" --output "$OUT" --dist "$DIST"
python3 tools/sign-installer-ota --build "$OUT/ram-installer/build.json" --dist "$DIST" --key "$KEY"
```

签名前独立审核构建产物和来源。签名工具要求仓库版本、构建公钥、镜像摘要和校验单一致，不覆盖已有签名。只发布经过验证的发布目录文件，包括四个预构建归档、清单、PREBUILT-SHA256SUMS、installer.img 和 installer.img.sig。GitHub 标签为 v 加版本号，测试版使用相同格式并勾选预发布。GitHub 客户端检查最近一页最多 100 条发布记录。没有匹配的签名资产时不会切换到上游。

内网服务器运行 `python3 tools/serve-release "$DIST" --bind 192.168.33.10`。可加 `--preview` 标记测试版。OTA 使用签名目录本身，不使用 `--installer` 覆盖文件。自建源需提供同格式的 /ota.json 和 /v版本号/ 下的资产。明文 HTTP 仅用于可信局域网，版本列表本身不受签名保护。Apple 资源仍需联网。

## 写入与恢复边界

发布者对仓库、机型、版本、文件名和镜像 SHA-256 的规范消息做 Ed25519 签名。平板使用当前安装器内置公钥验证，目标必须同时高于运行中的安装器和 ESP 上已装系统的项目版本。此机制不提供硬件防回滚或自动密钥轮换。未配置公钥的构建不显示 OTA 按钮。

安装器自更新仅写 ESP。两套环境使用 EFI/erhai-installer 及其 ota 子目录，共用原有备份和日志。先确认运行环境和菜单匹配，复用旧目录前移除它的备用入口，逐文件落盘并读回校验，最后替换菜单配置。保留默认系统，上一套可用环境由用户手动选择。FAT 断电仍可能损坏目录或菜单，模拟测试不提供断电安全保证。后续系统升级沿用原项目逻辑，必要时可能更新 boot_a，不能将其视为只写 ESP。
