/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026 Leo Zhang. */
#include <cassert>
#include <cstring>
#include <string>
#include <array>
#include "../../../sensors/Sm8750Sensors/SensorsFaultObserve.h"
int main() {
    // Real register geometry and non-fixed slot resolution, with a read allowlist. No write callback exists.
    std::array<uint32_t,0x100000/4> regs={};regs[0x20/4]=128;regs[0x24/4]=(6u<<28)|80;
    uint16_t sids[4]={0x1003,0x1083,0x1043,0x1063};
    for(unsigned i=0;i<4;++i){regs[(0x800+4*(21+i))/4]=0x80000000|sids[i];regs[(0xc00+4*(21+i))/4]=75-i;regs[((128+75-i)*4096+0x58)/4]=i+1;}
    auto regRead=[&](uint32_t at){assert(!(at&3)&&at<0x100000);assert(at!=0x68&&at!=0x70);return regs[at/4];};
    const auto oldRegs=regs;char output[65536]={};sm8750observe::Text ft={output,sizeof output};sensorsobserve::faults(ft,regRead,0x100000,sids);
    assert(regs==oldRegs&&!ft.truncated);std::string s=output;assert(s.find("sid=0x1083 slot=22")!=std::string::npos);assert(s.find("bank=72")!=std::string::npos);
    regs[0x24/4]=0xffffffff;memset(output,0,sizeof output);sm8750observe::Text bad={output,sizeof output};sensorsobserve::faults(bad,regRead,0x100000,sids);
    assert(std::string(output).find("unsupported-geometry")!=std::string::npos);
    puts("observe_host: PASS (dynamic routes/faults, no mutation)");
}
