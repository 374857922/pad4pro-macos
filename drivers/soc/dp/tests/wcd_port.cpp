// SPDX-License-Identifier: GPL-2.0-only
#include "DpPort.h"
#include "UsbssSwitch.h"
#include "WcdPlan.h"
#include <assert.h>
#include <stdio.h>
using namespace sm8750dp;
using namespace sm8750usbss;
int main() {
    for (unsigned orientation=0;orientation<2;++orientation) for (unsigned pin=3;pin<=6;++pin) {
        bool usb=pin==4||pin==6;
        uint8_t regs[0x500]={};
        const UsbssIo io={regs, [](void *r,uint16_t a,uint8_t *v){ *v=static_cast<uint8_t *>(r)[a]; return 0; },
                          [](void *r,uint16_t a,uint8_t v){ static_cast<uint8_t *>(r)[a]=v; return 0; }, [](void *,uint32_t){}};
        const auto readback=[&](unsigned a,uint8_t &v){ v=regs[a]; return true; };
        const auto p=wcdPlan(true,usb,orientation);
        assert(!applyDpMode(io,true,usb,orientation));
        assert(regs[0x403]==(usb?0xf8:0xe0));
        assert(regs[0x404]==((usb?0x14:0)|(orientation?0x80:0x40)));
        assert(wcdMatches(p,readback));
        regs[0x404]^=0xc0;
        assert(!wcdMatches(p,readback));
        assert(!applyDpMode(io,true,usb,orientation) && wcdMatches(p,readback));
        PortState s; PortEvent e; e.valid=true;e.dp=true;e.mux=usb?kMuxUsb3Dp:kMuxDp4;
        e.pin=pin;e.orientation=orientation;e.hpd=true;
        assert(portStep(s,e).changes & kChHpdUp);
        auto plan=plugPlan(s); assert(plan.drive && plan.lanes==(usb?2:4) && plan.usb3==usb);
        e.irq=true;assert(portStep(s,e).changes & kChIrqHpd);
        e.mux=kMuxNone;e.dp=false;assert(portStep(s,e).changes & kChHpdDown);
    }
    assert(!wcdPlan(true,true,2).valid);
    puts("WCD939x orientation, mux readback and HPD: PASS");
}
