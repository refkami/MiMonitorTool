#pragma once
// Private PortCls property set. No pointers, variable lengths or audio readback.
static const GUID GProMicSet = {0x75d5c7f3,0x4954,0x460b,{0x92,0xdf,0x51,0xb1,0xb6,0xb7,0x37,0x26}};
enum : unsigned { GProDemand=1, GProPcm=2, GProFlush=3, GProAbi=0x47504d01 };
struct GProState { unsigned abi, epoch; }; // zero epoch means no running capture
struct GProPacket { GProState state; unsigned char pcm[960]; };
static_assert(sizeof(GProPacket)==968, "Unexpected KS payload layout");
