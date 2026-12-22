// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Events.h"

#include <mach/mach_time.h>
#include <map>

namespace {

uint64_t deadlineAfter(uint64_t milliseconds) {
    static mach_timebase_info_data_t base;
    if (!base.denom) mach_timebase_info(&base);
    if (milliseconds > UINT64_MAX / NSEC_PER_MSEC / base.denom) return UINT64_MAX;
    return mach_absolute_time() + milliseconds * NSEC_PER_MSEC * base.denom / base.numer;
}

}  // namespace

@implementation AdrenoEvent {
    AdrenoDevice *__unsafe_unretained _device;
    mach_port_t _port;
    std::multimap<uint64_t, dispatch_block_t> _notifications;               // by the value each waits for
}

- (instancetype)initWithDevice:(AdrenoDevice *)device event:(adreno::Event *)event {
    if (!(self = [super init]) || !event) return nil;
    _device = device;
    _event = event;
    return self;
}
- (instancetype)initWithDevice:(AdrenoDevice *)device {
    return [self initWithDevice:device event:adreno::makeEvent(device->_gpu, 0)];
}
- (instancetype)initWithDevice:(AdrenoDevice *)device port:(mach_port_t)port label:(NSString *)label {
    self = [self initWithDevice:device event:adreno::openEvent(device->_gpu, port)];
    self.label = label;
    return self;
}

- (void)dealloc {
    if (_event) adreno::freeEvent(_device->_gpu, _event);
    if (_port) mach_port_deallocate(mach_task_self(), _port);
}

- (id<MTLDevice>)device { return _device; }
- (uint64_t)signaledValue { return adreno::value(_event); }
- (void)setSignaledValue:(uint64_t)value { adreno::signal(_device->_gpu, _event, value); }
- (BOOL)waitUntilSignaledValue:(uint64_t)value timeoutMS:(uint64_t)milliseconds {
    return adreno::wait(_device->_gpu, _event, value, deadlineAfter(milliseconds));
}

// One thread waits for all notifications, by waiting for the lowest value. Only a lower one that is asked for later takes another.
- (void)notifyListener:(MTLSharedEventListener *)listener atValue:(uint64_t)value block:(MTLSharedEventNotificationBlock)block {
    @synchronized(self) {
        const bool lowest = _notifications.empty() || value < _notifications.begin()->first;
        _notifications.emplace(value, ^{ dispatch_async(listener.dispatchQueue, ^{ block(self, self.signaledValue); }); });
        if (!lowest) return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ [self deliverNotifications]; });
}

- (void)deliverNotifications {
    for (;;) {
        uint64_t next;
        @synchronized(self) {
            const auto due = _notifications.upper_bound(self.signaledValue);
            for (auto one = _notifications.begin(); one != due; ++one) one->second();
            _notifications.erase(_notifications.begin(), due);
            if (_notifications.empty()) return;
            next = _notifications.begin()->first;
        }
        if (!adreno::wait(_device->_gpu, _event, next, UINT64_MAX)) return;
    }
}

- (mach_port_t)eventPort {
    @synchronized(self) {
        if (!_port) _port = adreno::exportEvent(_device->_gpu, _event);
        return _port;
    }
}
- (uint64_t)labelTraceID { return 0; }
- (MTLSharedEventHandle *)newSharedEventHandle { return [[MTLSharedEventHandle alloc] initWithSharedEvent:self]; }
- (BOOL)supportsRollback { return NO; }
- (BOOL)enableBarrier { return NO; }
- (void)setEnableBarrier:(BOOL)enable {}

REFUSED_OBJECT(IOSurfaceSharedEvent)

@end

@implementation AdrenoFence {
    AdrenoDevice *__unsafe_unretained _device;
}

- (instancetype)initWithDevice:(AdrenoDevice *)device {
    if ((self = [super init])) _device = device;
    return self;
}
- (id<MTLDevice>)device { return _device; }

@end
