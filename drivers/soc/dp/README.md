<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

SM8750 经 USB-C 的 DisplayPort：在口的负责人 Sm8750UsbHost 的线程上运行（`Sm8750UsbcPort.h`），管 QMP PHY 的显示那一半、AUX、EDID、链路训练和视频流；PHY 的公共部分和 USB 3 那一半归口的负责人（`ComboPhy.h`）。`DpOutput.h` 排步骤，`DpSource.h` 写寄存器；扫描输出由 Sm8750Dpu 做（`Sm8750DpuOutput.h`），NativeGopDisplay 把显示器交给 macOS（`Sm8750DpClient.h`）。

引导参数 `sm8750-dp`：0 不工作（默认）；1 按插拔工作；2、3 不接显示器，在开路的链路上分别输出 1440p60 和 4K60。
