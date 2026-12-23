<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

SM8750 DisplayPort over USB-C: port events, the analog switch (WCD939x-USBSS, `Sm8750Usbss.h`; this driver is its only writer), the QMP PHY, AUX, EDID, link training and the video stream. `DpOutput.h` orders the steps and `DpSource.h` writes the registers; Sm8750Dpu scans out (`Sm8750DpuOutput.h`) and NativeGopDisplay hands the display to macOS (`Sm8750DpClient.h`).

Boot argument `sm8750-dp`: 0 publishes the port state only (default); 1 follows the plug; 2 and 3 need no display and send 1440p60 and 4K60 on an open link.
