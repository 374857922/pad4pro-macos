<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

USB-C 端口事件跟踪和 SM8750 DisplayPort 软件模型，包含 EDID、AUX、链路训练及 QMP PHY。驱动是 USB-C 模拟开关（WCD939x-USBSS，`Sm8750Usbss.h`）的唯一写者；当前服务只发布端口状态，不启动外屏输出。
