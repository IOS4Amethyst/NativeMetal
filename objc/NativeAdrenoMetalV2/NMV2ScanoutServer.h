// SPDX-License-Identifier: MIT
// GPU hand-off server for the GopFramebuffer display path (kernel boot-arg sheng-fb-gpu=1).
//
// Without a client the display driver copies every compositor frame into the firmware scanout with the CPU
// (about 13 MB per frame on amethyst, ~60 ms, ~15 fps). With one, the driver offers the frame instead: this
// thread waits for it (NGP_METHOD_WAIT_SWAP maps the frame's pages into this task), the GPU copies it into the
// scanout mapping (memory type 0x5343 of a hand-off-only accelerator connection), and NGP_METHOD_COMPLETE_SWAP
// retires the swap with the GPU's verdict. A failed copy is reported as failed, and the driver then uses its own
// CPU path for that frame, so a broken GPU copy degrades to today's behaviour instead of a frozen screen.
//
// Same protocol as UniXNU drivers/AdrenoMetal/GpuScanoutClient.h + GpuScanoutPresenter.h (MIT), BGRX8888 only
// and blit only: the kernel's CPU path copies the pixels unchanged, alpha included, so a blit matches it.
// Calls reach the kernel through the accelerator tunnel ({'NTNL', 0x7000 + method, payload} on any selector the
// sandbox admitted), which is what the original sandbox profiles allow for the render server.
#pragma once
#if TARGET_OS_IPHONE && !defined(NM_V2_HOST_TEST)
#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <os/log.h>

namespace nm_v2_scanout {

// NativeGOPWire.h (the display driver's wire records).
enum : uint32_t { kBgrx8888 = 1, kVersion = 1, kMethodMode = 0, kMethodWaitSwap = 2, kMethodCompleteSwap = 3 };
struct Mode { uint32_t version, format; uint64_t width, height, stride, bytes; };
struct Wait { uint64_t timeout_ms; };
struct Swap { uint64_t sequence, address, bytes, stride; uint32_t width, height, format, reserved; };
struct Complete { uint64_t sequence; uint32_t status, reserved; };
static_assert(sizeof(Mode) == 40 && sizeof(Wait) == 8 && sizeof(Swap) == 48 && sizeof(Complete) == 16, "GOP hand-off ABI");

// NativeAdrenoPublish.cpp (the accelerator's user client).
enum : uint32_t {
    kHandoffOpenType = 0x4148,   // 'AH': hand-off only, takes no GPU slot
    kScanoutMemoryType = 0x5343, // 'SC': the firmware framebuffer, writable
    kTunnelMagic = 0x4e544e4c,   // 'NTNL'
    kTunnelProbe = 0xffffffffu,
    kHandoffBase = 0x7000,
};
constexpr uint32_t kIOReturnTimeoutValue = 0xe00002d6u;
constexpr uint32_t kIOReturnErrorValue = 0xe00002bcu;
constexpr uint32_t kMapAnywhereInhibitCache = 0x101;

using OpenFn = kern_return_t (*)(mach_port_t, task_port_t, uint32_t, mach_port_t *);
using CloseFn = kern_return_t (*)(mach_port_t);
using StructFn = kern_return_t (*)(mach_port_t, uint32_t, const void *, size_t, void *, size_t *);
using MapFn = kern_return_t (*)(mach_port_t, uint32_t, task_port_t, mach_vm_address_t *, mach_vm_size_t *, uint32_t);

struct Link {
    mach_port_t conn = 0;
    uint32_t selector = 0;
    StructFn call = nullptr;
    MapFn map = nullptr;

    // One tunnelled hand-off method; returns the IOReturn.
    int method(uint32_t m, const void *in, size_t inSize, void *out, size_t outSize) {
        uint8_t buffer[8 + 64];
        if (inSize > 64) return (int)kIOReturnErrorValue;
        const uint32_t header[2] = {kTunnelMagic, kHandoffBase + m};
        memcpy(buffer, header, 8);
        if (inSize) memcpy(buffer + 8, in, inSize);
        size_t o = outSize;
        return call(conn, selector, buffer, 8 + inSize, outSize ? out : nullptr, outSize ? &o : nullptr);
    }
    // The first selector the sandbox admits carries the tunnel.
    bool probe() {
        const uint32_t header[2] = {kTunnelMagic, kTunnelProbe};
        for (uint32_t s = 0; s < 256; ++s)
            if (call(conn, s, header, sizeof header, nullptr, nullptr) == KERN_SUCCESS) {selector = s; return true;}
        return false;
    }
};

static os_log_t scanoutLog() {
    static os_log_t l = os_log_create("org.blu-sharky.NativeAdrenoMetalV2", "scanout");
    return l;
}

class Server {
public:
    Server(id<MTLDevice> device, Link link) : device_(device), link_(link) {}

    // Reads the display mode, maps the scanout and imports it into the GPU.
    bool open() {
        Mode mode = {};
        int status = link_.method(kMethodMode, nullptr, 0, &mode, sizeof mode);
        if (status || mode.version != kVersion || mode.format != kBgrx8888 || !mode.width || !mode.height ||
            mode.stride < mode.width * 4 || mode.bytes < mode.stride * mode.height) {
            os_log_error(scanoutLog(), "scanout: mode refused rc=0x%x v%u f%u", (unsigned)status, mode.version, mode.format);
            return false;
        }
        mach_vm_address_t address = 0;
        mach_vm_size_t length = 0;
        status = link_.map(link_.conn, kScanoutMemoryType, mach_task_self(), &address, &length, kMapAnywhereInhibitCache);
        const size_t page = (size_t)getpagesize();
        const size_t bytes = (size_t)((mode.bytes + page - 1) & ~(uint64_t)(page - 1));
        if (status || !address || (address & (page - 1)) || length < bytes) {
            os_log_error(scanoutLog(), "scanout: map failed rc=0x%x len=%llu", (unsigned)status, (unsigned long long)length);
            return false;
        }
        width_ = (uint32_t)mode.width; height_ = (uint32_t)mode.height; stride_ = (size_t)mode.stride;
        queue_ = [device_ newCommandQueue];
        target_ = queue_ ? [device_ newBufferWithBytesNoCopy:(void *)(uintptr_t)address length:bytes
                                                     options:MTLResourceStorageModeShared deallocator:nil] : nil;
        if (!target_) {os_log_error(scanoutLog(), "scanout: GPU import of the scanout failed"); return false;}
        os_log(scanoutLog(), "scanout: serving %ux%u stride %zu", width_, height_, stride_);
        return true;
    }

    // One wait (at most timeoutMs) and, when a frame was offered, its GPU copy and completion. False ends serving.
    bool serveOne(uint64_t timeoutMs) {
        Wait wait = {timeoutMs};
        Swap swap = {};
        const int status = link_.method(kMethodWaitSwap, &wait, sizeof wait, &swap, sizeof swap);
        if (status) {
            if ((uint32_t)status == kIOReturnTimeoutValue) return true;
            os_log_error(scanoutLog(), "scanout: wait failed rc=0x%x after %llu frames", (unsigned)status, (unsigned long long)frames_);
            return false;
        }
        const bool ok = copy(swap);
        Complete done = {swap.sequence, ok ? 0u : kIOReturnErrorValue, 0};
        const int completed = link_.method(kMethodCompleteSwap, &done, sizeof done, nullptr, 0);
        if (ok) ++frames_; else if (failures_++ < 4) os_log_error(scanoutLog(), "scanout: GPU copy failed (frame %llu)", (unsigned long long)frames_);
        if (completed) {os_log_error(scanoutLog(), "scanout: complete failed rc=0x%x", (unsigned)completed); return false;}
        return true;
    }

private:
    bool copy(const Swap &swap) {
        const size_t page = (size_t)getpagesize(), row = (size_t)swap.width * 4;
        if (swap.format != kBgrx8888 || !swap.address || (swap.address & (page - 1)) || swap.width != width_ ||
            swap.height != height_ || swap.stride < row || !swap.bytes || swap.stride * (swap.height - 1) + row > swap.bytes)
            return false;
        @autoreleasepool {
            // The kernel maps every offered frame afresh, so the source is imported per frame.
            const size_t bytes = (size_t)((swap.bytes + page - 1) & ~(uint64_t)(page - 1));
            id<MTLBuffer> source = [device_ newBufferWithBytesNoCopy:(void *)(uintptr_t)swap.address length:bytes
                                                             options:MTLResourceStorageModeShared deallocator:nil];
            if (!source) return false;
            id<MTLCommandBuffer> commands = [queue_ commandBuffer];
            id<MTLBlitCommandEncoder> blit = commands ? [commands blitCommandEncoder] : nil;
            if (!blit) return false;
            const size_t stride = (size_t)swap.stride;
            if (stride == stride_) {
                // Equal pitch: one contiguous run.
                [blit copyFromBuffer:source sourceOffset:0 toBuffer:target_ destinationOffset:0 size:stride * (swap.height - 1) + row];
            } else {
                id<MTLTexture> texture = nil;
                if (!(stride % [device_ minimumLinearTextureAlignmentForPixelFormat:MTLPixelFormatBGRA8Unorm])) {
                    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                                 width:swap.width height:swap.height mipmapped:NO];
                    d.storageMode = MTLStorageModeShared;
                    d.usage = MTLTextureUsageShaderRead;
                    texture = [source newTextureWithDescriptor:d offset:0 bytesPerRow:stride];
                }
                if (texture) {
                    // A linear texture over the surface pages reads its pitch and writes the scanout's.
                    [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                               sourceSize:MTLSizeMake(swap.width, swap.height, 1) toBuffer:target_ destinationOffset:0
                      destinationBytesPerRow:stride_ destinationBytesPerImage:stride_ * swap.height];
                } else {
                    for (uint32_t y = 0; y < swap.height; ++y)
                        [blit copyFromBuffer:source sourceOffset:y * stride toBuffer:target_ destinationOffset:y * stride_ size:row];
                }
            }
            [blit endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            return commands.status == MTLCommandBufferStatusCompleted;
        }
    }

    id<MTLDevice> device_;
    Link link_;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLBuffer> target_ = nil;
    uint32_t width_ = 0, height_ = 0;
    size_t stride_ = 0;
    uint64_t frames_ = 0, failures_ = 0;
};

struct Start { id<MTLDevice> device; mach_port_t service; };

static void *run(void *arg) {
    Start *start = static_cast<Start *>(arg);
    // This thread carries every frame to the screen.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY | RTLD_LOCAL);
    OpenFn openFn = iokit ? reinterpret_cast<OpenFn>(dlsym(iokit, "IOServiceOpen")) : nullptr;
    CloseFn closeFn = iokit ? reinterpret_cast<CloseFn>(dlsym(iokit, "IOServiceClose")) : nullptr;
    Link link;
    link.call = iokit ? reinterpret_cast<StructFn>(dlsym(iokit, "IOConnectCallStructMethod")) : nullptr;
    link.map = iokit ? reinterpret_cast<MapFn>(dlsym(iokit, "IOConnectMapMemory64")) : nullptr;
    // Let the compositor's own device finish coming up first, as the original plugin does.
    sleep(3);
    kern_return_t rc = KERN_FAILURE;
    if (!openFn || !closeFn || !link.call || !link.map) {
        os_log_error(scanoutLog(), "scanout: IOKit entry points missing");
    } else if ((rc = openFn(start->service, mach_task_self(), kHandoffOpenType, &link.conn)) != KERN_SUCCESS || !link.conn) {
        os_log_error(scanoutLog(), "scanout: hand-off open refused rc=0x%x", (unsigned)rc);
        link.conn = 0;
    } else if (!link.probe()) {
        os_log_error(scanoutLog(), "scanout: no admitted selector");
    } else {
        @autoreleasepool {
            Server server(start->device, link);
            if (server.open())
                while (server.serveOne(500)) {}
        }
    }
    if (link.conn && closeFn) closeFn(link.conn);
    // The device and the service port are kept: the device is process-long in the render server.
    delete start;
    return nullptr;
}

// Starts the server once per process, in the render server only (it is the process that owns the display's swaps).
static void startIfCompositor(id<MTLDevice> device, io_service_t service) {
    const char *name = getprogname();
    if (!device || !service || !name || strcmp(name, "backboardd") != 0) return;
    const char *off = getenv("NM_V2_SCANOUT_SERVER");
    if (off && off[0] == '0') return;
    static bool started = false;
    static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    os_unfair_lock_lock(&lock);
    const bool first = !started;
    started = true;
    os_unfair_lock_unlock(&lock);
    if (!first) return;
    Start *start = new Start{device, service};
    pthread_t thread;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attributes, 1u << 20);
    if (pthread_create(&thread, &attributes, run, start) != 0) delete start;
    pthread_attr_destroy(&attributes);
}

}  // namespace nm_v2_scanout
#endif
