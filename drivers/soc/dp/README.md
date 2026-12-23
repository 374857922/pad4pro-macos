<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

SM8750 经 USB-C 的 DisplayPort：端口事件、模拟开关（WCD939x-USBSS，`Sm8750Usbss.h`，本驱动是唯一写者）、QMP PHY、AUX、EDID、链路训练和视频流。`DpOutput.h` 排步骤，`DpSource.h` 写寄存器；扫描输出由 Sm8750Dpu 做（`Sm8750DpuOutput.h`），NativeGopDisplay 把显示器交给 macOS（`Sm8750DpClient.h`）。

引导参数 `sm8750-dp`：0 只发布端口状态（默认）；1 按插拔工作；2、3 不接显示器，在开路的链路上分别输出 1440p60 和 4K60。
