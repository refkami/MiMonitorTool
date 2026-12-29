#pragma once
#include "Format.h"
#include "Queue.h"

// One nonpaged instance per WaveRT miniport. Never hold the spinlock across
// PortCls buffer access, allocation, logging, network activity or a wait.
#pragma code_seg(push)
#pragma code_seg()
struct GProBridge {
    KSPIN_LOCK lock;
    GProQueue audio;
    GProBridge() { KeInitializeSpinLock(&lock); }
    void run(bool on) {
        KIRQL irql;
        KeAcquireSpinLock(&lock,&irql);
        audio.run(on);
        KeReleaseSpinLock(&lock,irql);
    }
    void read(PUCHAR dst, ULONG bytes) {
        while (bytes) {
            ULONG n=min(bytes,3840UL);
            KIRQL irql;
            KeAcquireSpinLock(&lock,&irql);
            audio.read(dst,n);
            KeReleaseSpinLock(&lock,irql);
            dst+=n;
            bytes-=n;
        }
    }
    NTSTATUS property(PPCPROPERTY_REQUEST r) {
        const ULONG id=r->PropertyItem->Id;
        const ULONG bytes=r->ValueSize;
        r->ValueSize=0;
        if (!r->Value || r->InstanceSize) return STATUS_INVALID_PARAMETER;
        KIRQL irql;
        if (id==GProDemand && r->Verb==KSPROPERTY_TYPE_GET && bytes==sizeof(GProState)) {
            KeAcquireSpinLock(&lock,&irql);
            GProState result={GProAbi,audio.epoch};
            KeReleaseSpinLock(&lock,irql);
            RtlCopyMemory(r->Value,&result,sizeof(result));
            r->ValueSize=sizeof(result);
            return STATUS_SUCCESS;
        }
        if (r->Verb!=KSPROPERTY_TYPE_SET ||
            !((id==GProPcm && bytes==sizeof(GProPacket)) ||
              (id==GProFlush && bytes==sizeof(GProState)))) return STATUS_INVALID_PARAMETER;
        GProPacket p={};
        RtlCopyMemory(&p,r->Value,bytes);
        if (p.state.abi!=GProAbi || !p.state.epoch) return STATUS_INVALID_PARAMETER;
        KeAcquireSpinLock(&lock,&irql);
        bool valid=audio.epoch==p.state.epoch;
        if (valid) {
            if (id==GProFlush) audio.clear();
            else audio.push(p.state.epoch,p.pcm);
        }
        KeReleaseSpinLock(&lock,irql);
        RtlSecureZeroMemory(&p,sizeof(p));
        return valid ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
    }
};
#pragma code_seg(pop)
