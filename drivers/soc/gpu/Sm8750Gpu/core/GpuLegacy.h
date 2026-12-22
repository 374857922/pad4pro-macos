/* SPDX-License-Identifier: MIT */
#ifndef GPU_LEGACY_H
#define GPU_LEGACY_H
#include "GpuDevice.h"
#include "GpuFrame.h"

/* The user interface NativeAdrenoABI.h and its Turnip speak, served by the same device: every connection's jobs go through one queue, first
 * in, first out, and the client picks GPU addresses inside a window of its own. It goes as a whole with the last program that opens it;
 * then GpuPoolStart falls to the end of the GMEM window and GpuConnection::window goes too. */
enum : uint32_t {GpuLegacyOpenType=0x4147,GpuLegacyHoldOpenType=0x4148};
enum : uint64_t {GpuPoolStart=UINT64_C(384)<<30};      /* the clients' windows end here */

class GpuLegacy final {
public:
    /* A client of either open type; connection is null for GpuLegacyHoldOpenType. */
    struct Client {GpuConnection *connection;void *task;bool display;};

    IOReturn start(GpuDevice *);
    IOReturn open(Client *);
    /* Before GpuDevice::close(). */
    void close(Client *);
    IOReturn call(Client *,uint32_t method,const void *in,size_t in_bytes,void *out,size_t out_bytes);
    /* The memory behind a CPU map token, retained. */
    IOMemoryDescriptor *copyMemory(Client *,uint32_t token);

    /* These jobs do not say which surfaces they write: a frame waits for all submitted before it, and for the ones the render server said it
     * is about to submit (its holds). */
    void capture(GpuSwap *);
    IOReturn wait(const GpuSwap &,uint64_t deadline,uint64_t wanted,uint32_t *seq);

private:
    /* Window 0 is the render server's. HoldMs: it may never submit; as long as the display waited before (commit 619a2d3b,
     * kDisplayHoldWaitMs). */
    enum : uint32_t {Windows=65,Holds=64,HoldMs=2000};
    /* A frame the render server committed whose jobs are still to come. */
    struct Hold {uint64_t ticket,value;const Client *owner;bool open;};
    GpuDevice *device_=nullptr;
    GpuTimeline *queue_=nullptr;
    Hold holds_[Holds]{};                              /* ticket t is at t % Holds */
    uint64_t next_ticket_=1;
    uint32_t waiting_=0;

    static uint64_t windowStart(uint32_t window);
    GpuBuffer *bufferLocked(GpuConnection *,uint64_t handle);
    IOReturn addBuffer(GpuConnection *,GpuBuffer *,IOReturn made,uint64_t *handle);
    IOReturn map(GpuConnection *,const struct NativeAdrenoAbiBoMap &);
    IOReturn free(GpuConnection *,uint64_t handle);
    IOReturn submit(GpuConnection *,const struct NativeAdrenoAbiSubmit &,uint64_t *fence);
    IOReturn waitFence(GpuConnection *,uint64_t fence,uint64_t timeout_ns);
    IOReturn hold(Client *,uint64_t ticket,uint32_t op,uint64_t *out);
    void endHoldsLocked(const Client *,uint64_t ticket);
    void wake();
};
#endif
