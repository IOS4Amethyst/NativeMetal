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
//
// The scanout's pitch (4880 on amethyst) is not a multiple of 64, which the A2D engine needs, so the plain blit falls
// back to the command processor (~1 GB/s, 13.6 ms measured). Boot argument nmsf=1 copies in A2D strips instead, see
// NMV2ScanoutStrips.h. Off by default; it first has to copy a test picture correctly between two private buffers, and
// any refusal or GPU error returns to the plain blit for good. The "NMS" lines name the copy in use.
#pragma once
#include "NMV2ScanoutStrips.h"
#if TARGET_OS_IPHONE && !defined(NM_V2_HOST_TEST)
#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <os/log.h>
#include <stdio.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>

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

// Progress for the UFS log. The accelerator counts and refuses an open of type 0x4147<value>: values below 0x7000 are kept as marks
// (the last six are printed in the kernel's "ASTEROIDS GPU: user" rows), 0x7ffe starts the "report" line and 0x70<c> appends a
// character to it. Nothing is opened, so this works whatever state the hand-off is in.
struct Reporter {
    mach_port_t service = 0;
    OpenFn openFn = nullptr;
    CloseFn closeFn = nullptr;
    void open(uint32_t value) const {
        mach_port_t c = 0;
        if (openFn && service && openFn(service, mach_task_self(), 0x41470000u | (value & 0xffffu), &c) == KERN_SUCCESS && c && closeFn) closeFn(c);
    }
    void mark(uint32_t value) const { open(value & 0x6fffu); }
    void text(const char *line) const {
        open(0x7ffe);
        for (const char *p = line; *p && p - line < 63; ++p) open(0x7000u | (uint8_t)*p);
        // The kernel prints its rows when the marks change, not the text: a mark after the line gets it printed.
        mark(0x6a10);
    }
};
enum : uint32_t {
    kMarkStarted = 0x6a01, kMarkOpened = 0x6a02, kMarkProbed = 0x6a03, kMarkMode = 0x6a04, kMarkMapped = 0x6a05,
    kMarkServing = 0x6a06, kMarkFirstFrame = 0x6a07, kMarkStopped = 0x6a0f,
};

class Server {
public:
    Server(id<MTLDevice> device, Link link, const Reporter &reporter) : device_(device), link_(link), reporter_(reporter) {}
    int step = 0;          // where open() stopped: 1 mode, 2 map, 3 scanout import, 4 queue, 5 serving
    int error = 0;
    char detail[40] = {};
    uint64_t frames() const { return frames_; }
    uint64_t failures() const { return failures_; }

    // Reads the display mode, maps the scanout and imports it into the GPU.
    bool open() {
        Mode mode = {};
        step = 1;
        int status = link_.method(kMethodMode, nullptr, 0, &mode, sizeof mode);
        if (status || mode.version != kVersion || mode.format != kBgrx8888 || !mode.width || !mode.height ||
            mode.stride < mode.width * 4 || mode.bytes < mode.stride * mode.height) {
            error = status ? status : -1;
            snprintf(detail, sizeof detail, "v%u f%u %llux%llu", mode.version, mode.format, (unsigned long long)mode.width,
                     (unsigned long long)mode.height);
            os_log_error(scanoutLog(), "scanout: mode refused rc=0x%x v%u f%u", (unsigned)status, mode.version, mode.format);
            return false;
        }
        reporter_.mark(kMarkMode);
        step = 2;
        // The scanout is mapped once; a retry after a later failure reuses it.
        const size_t page = (size_t)getpagesize();
        const size_t bytes = (size_t)((mode.bytes + page - 1) & ~(uint64_t)(page - 1));
        if (!scanout_) {
            mach_vm_address_t address = 0;
            mach_vm_size_t length = 0;
            status = link_.map(link_.conn, kScanoutMemoryType, mach_task_self(), &address, &length, kMapAnywhereInhibitCache);
            // The driver reports the framebuffer's exact size (13234560, not a page multiple); the mapping itself
            // covers whole pages, so the page-rounded import stays inside it (as the stock GpuScanoutClient does).
            if (status || !address || (address & (page - 1)) || length < mode.bytes) {
                error = status ? status : -1;
                snprintf(detail, sizeof detail, "a%llx l%llu", (unsigned long long)address, (unsigned long long)length);
                os_log_error(scanoutLog(), "scanout: map failed rc=0x%x len=%llu", (unsigned)status, (unsigned long long)length);
                return false;
            }
            scanout_ = (void *)(uintptr_t)address;
        }
        reporter_.mark(kMarkMapped);
        width_ = (uint32_t)mode.width; height_ = (uint32_t)mode.height; stride_ = (size_t)mode.stride;
        step = 3;
        target_ = [device_ newBufferWithBytesNoCopy:scanout_ length:bytes options:MTLResourceStorageModeShared deallocator:nil];
        if (!target_) {
            error = -1;
            NMV2DeviceState *st = nm_v2_state(device_);
            char buffer[160] = {};
            const char *why = st && st->_dev ? nm_v2_fetch_dev_err(st->_dev, buffer, sizeof buffer) : "no state";
            snprintf(detail, sizeof detail, "%s", why ? why : "?");
            os_log_error(scanoutLog(), "scanout: GPU import of the scanout failed: %{public}s", why ? why : "?");
            return false;
        }
        // Only now a queue: a second queue in the render server is not created unless the hand-off can actually serve.
        step = 4;
        queue_ = [device_ newCommandQueue];
        if (!queue_) {error = -1; target_ = nil; return false;}
        prepareStrips();
        step = 5;
        os_log(scanoutLog(), "scanout: serving %ux%u stride %zu copy %{public}s", width_, height_, stride_, copyName_);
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
        const uint64_t began = mach_absolute_time();
        const bool ok = copy(swap);
        lastTicks_ = mach_absolute_time() - began;
        Complete done = {swap.sequence, ok ? 0u : kIOReturnErrorValue, 0};
        const int completed = link_.method(kMethodCompleteSwap, &done, sizeof done, nullptr, 0);
        if (ok && !frames_) reporter_.mark(kMarkFirstFrame);
        if (ok) ++frames_; else if (failures_++ < 4) os_log_error(scanoutLog(), "scanout: GPU copy failed (frame %llu)", (unsigned long long)frames_);
        if (completed) {os_log_error(scanoutLog(), "scanout: complete failed rc=0x%x", (unsigned)completed); return false;}
        return true;
    }
    uint32_t lastUs() const { return ticksToUs(lastTicks_); }
    // The copy in use: "a2d", or "cp:" and the reason (off, noarg, plan<n>, mem, view, gpu, bad<row>, swap<n>, fail).
    const char *copyName() const { return copyName_; }
    // The self-check's times for one frame, 0 when it did not run.
    uint32_t checkStripsUs() const { return checkStripsUs_; }
    uint32_t checkPlainUs() const { return checkPlainUs_; }

private:
    static uint32_t ticksToUs(uint64_t ticks) {
        mach_timebase_info_data_t base = {};
        mach_timebase_info(&base);
        return base.denom ? (uint32_t)(ticks * base.numer / base.denom / 1000ull) : 0;
    }

    void usePlain(const char *why, uint32_t value = ~0u) {
        strips_ = false;
        for (id<MTLTexture> __strong &view : views_) view = nil;
        if (value == ~0u) snprintf(copyName_, sizeof copyName_, "cp:%s", why);
        else snprintf(copyName_, sizeof copyName_, "cp:%s%u", why, value);
    }

    // NM_V2_SCANOUT_A2D=0/1 wins over the boot argument nmsf=1. Null when switched on, otherwise why not.
    static const char *stripsRefused() {
        const char *env = getenv("NM_V2_SCANOUT_A2D");
        if (env && (env[0] == '0' || env[0] == '1')) return env[0] == '1' ? nullptr : "off";
        char args[2048] = {};
        size_t size = sizeof args - 1;
        if (sysctlbyname("kern.bootargs", args, &size, nullptr, 0) != 0) return "noarg";
        return nm_v2_bootarg_token(args, "nmsf=1") ? nullptr : "off";
    }

    // One texture per strip over the target; a strip's base and pitch are multiples of 64, so these are plain views.
    bool makeViews(id<MTLBuffer> target, const StripPlan &plan, id<MTLTexture> __strong *views) {
        for (uint32_t k = 0; k < plan.count; ++k) {
            const StripPlan::Strip &s = plan.strips[k];
            MTLTextureDescriptor *d = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:plan.pixelBytes == 16 ? MTLPixelFormatRGBA32Uint : MTLPixelFormatR32Uint
                                             width:s.x + plan.width height:s.rows mipmapped:NO];
            d.storageMode = MTLStorageModeShared;
            d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            views[k] = [target newTextureWithDescriptor:d offset:(NSUInteger)s.dstOffset bytesPerRow:(NSUInteger)plan.dstPitch];
            if (!views[k]) return false;
        }
        return true;
    }

    static void encodeStrips(id<MTLBlitCommandEncoder> blit, id<MTLBuffer> source, const StripPlan &plan,
                             id<MTLTexture> __strong *views) {
        for (uint32_t k = 0; k < plan.count; ++k) {
            const StripPlan::Strip &s = plan.strips[k];
            [blit copyFromBuffer:source sourceOffset:(NSUInteger)s.srcOffset sourceBytesPerRow:(NSUInteger)plan.srcPitch
                sourceBytesPerImage:(NSUInteger)(plan.srcPitch * s.rows) sourceSize:MTLSizeMake(plan.width, s.rows, 1)
                          toTexture:views[k] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(s.x, 0, 0)];
        }
    }

    // Encodes with `encode`, waits for the GPU, and reports success.
    template <typename Encode> bool submit(Encode encode) {
        id<MTLCommandBuffer> commands = [queue_ commandBuffer];
        id<MTLBlitCommandEncoder> blit = commands ? [commands blitCommandEncoder] : nil;
        if (!blit) return false;
        encode(blit);
        [blit endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        return commands.status == MTLCommandBufferStatusCompleted;
    }

    // Decides once whether frames are copied in strips. Nothing here touches the scanout except making the views.
    void prepareStrips() {
        const char *refused = stripsRefused();
        if (refused) return usePlain(refused);
        const uint64_t row = (uint64_t)width_ * 4, bytes = [target_ length];
        const uint64_t srcStride = (row + 63) & ~63ull;  // the compositor's surfaces; copy() plans again if one differs
        const StripError error = planStrips(row, height_, srcStride, srcStride * height_, stride_, bytes, plan_);
        if (error != StripError::None) return usePlain("plan", (uint32_t)error);
        @autoreleasepool {
            // Two buffers of a frame each (about 28 MB), released on return.
            id<MTLBuffer> source = [device_ newBufferWithLength:(NSUInteger)(srcStride * height_) options:MTLResourceStorageModeShared];
            id<MTLBuffer> target = [device_ newBufferWithLength:(NSUInteger)bytes options:MTLResourceStorageModeShared];
            if (!source || !target || ![source contents] || ![target contents]) return usePlain("mem");
            fillPattern([source contents], srcStride * height_);
            memset([target contents], kGuardByte, (size_t)bytes);
            id<MTLTexture> views[StripPlan::kMaxStrips] = {};
            if (!makeViews(target, plan_, views)) return usePlain("view");
            // Twice each: the first run pays for page mapping and clocks, the second is the time reported.
            id<MTLTexture> __strong *checkViews = views;
            for (int i = 0; i < 2; ++i) {
                const uint64_t began = mach_absolute_time();
                if (!submit([&](id<MTLBlitCommandEncoder> blit) { encodeStrips(blit, source, plan_, checkViews); })) return usePlain("gpu");
                checkStripsUs_ = ticksToUs(mach_absolute_time() - began);
            }
            const uint32_t wrong = checkPattern([target contents], bytes, stride_, srcStride, row, height_);
            if (wrong) return usePlain("bad", wrong);
            for (int i = 0; i < 2; ++i) {
                const uint64_t began = mach_absolute_time();
                if (!submit([&](id<MTLBlitCommandEncoder> blit) {
                        encodePlain(blit, source, (size_t)srcStride, target, width_, height_);
                    })) break;
                checkPlainUs_ = ticksToUs(mach_absolute_time() - began);
            }
        }
        if (!makeViews(target_, plan_, views_)) return usePlain("view");
        planStride_ = srcStride;
        planBytes_ = srcStride * height_;
        strips_ = true;
        snprintf(copyName_, sizeof copyName_, "a2d");
    }

    // The copy without strips: whole frame at equal pitch, a texture blit otherwise, single rows as the last resort.
    void encodePlain(id<MTLBlitCommandEncoder> blit, id<MTLBuffer> source, size_t stride, id<MTLBuffer> target, uint32_t width,
                     uint32_t height) {
        const size_t row = (size_t)width * 4;
        if (stride == stride_) {
            // Equal pitch: one contiguous run.
            [blit copyFromBuffer:source sourceOffset:0 toBuffer:target destinationOffset:0 size:stride * (height - 1) + row];
            return;
        }
        id<MTLTexture> texture = nil;
        if (!(stride % [device_ minimumLinearTextureAlignmentForPixelFormat:MTLPixelFormatBGRA8Unorm])) {
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                         width:width height:height mipmapped:NO];
            d.storageMode = MTLStorageModeShared;
            d.usage = MTLTextureUsageShaderRead;
            texture = [source newTextureWithDescriptor:d offset:0 bytesPerRow:stride];
        }
        if (texture) {
            // A linear texture over the surface pages reads its pitch and writes the scanout's.
            [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(width, height, 1) toBuffer:target destinationOffset:0
              destinationBytesPerRow:stride_ destinationBytesPerImage:stride_ * height];
        } else {
            for (uint32_t y = 0; y < height; ++y)
                [blit copyFromBuffer:source sourceOffset:y * stride toBuffer:target destinationOffset:y * stride_ size:row];
        }
    }

    bool copy(const Swap &swap) {
        const size_t page = (size_t)getpagesize(), row = (size_t)swap.width * 4;
        if (swap.format != kBgrx8888 || !swap.address || (swap.address & (page - 1)) || swap.width != width_ ||
            swap.height != height_ || swap.stride < row || !swap.bytes || swap.stride * (swap.height - 1) + row > swap.bytes)
            return false;
        @autoreleasepool {
            const size_t bytes = (size_t)((swap.bytes + page - 1) & ~(uint64_t)(page - 1));
            id<MTLBuffer> source = sourceFor(swap.reserved, swap.address, bytes);
            if (!source) return false;
            const size_t stride = (size_t)swap.stride;
            if (strips_ && stride != stride_) {
                if (stride != planStride_ || bytes < planBytes_) {
                    // Another source pitch or a shorter mapping: only the source side of the plan changes, the views stay.
                    const StripError error = planStrips(row, height_, stride, bytes, stride_, [target_ length], plan_);
                    if (error == StripError::None) {planStride_ = stride; planBytes_ = bytes;}
                    else fallBack("swap", (uint32_t)error);
                }
                if (strips_) {
                    if (submit([&](id<MTLBlitCommandEncoder> blit) { encodeStrips(blit, source, plan_, views_); })) return true;
                    fallBack("fail");
                }
            }
            // Also redoes a frame whose strips failed.
            return submit([&](id<MTLBlitCommandEncoder> blit) { encodePlain(blit, source, stride, target_, swap.width, swap.height); });
        }
    }

    // While serving: back to the plain blit for good, and say so at once.
    void fallBack(const char *why, uint32_t value = ~0u) {
        usePlain(why, value);
        char line[64];
        snprintf(line, sizeof line, "NMS f%llu now %s", (unsigned long long)frames_, copyName_);
        reporter_.text(line);
        os_log_error(scanoutLog(), "scanout: strips stopped, %{public}s", copyName_);
    }

    // The kernel keeps each compositor surface's mapping under an id (Swap.reserved, 0: this frame only) and keeps more of them (6) than
    // this cache, so a cached import still has its pages. Importing 13 MB per frame cost a BoMap and a BoFree each (gpu25: ~23 ms per
    // copy, 77 GB mapped in 574 s); the stock GpuScanoutPresenter caches the same way.
    static constexpr unsigned kSources = 4;
    struct Source { uint32_t mapping; uint64_t address; size_t bytes; uint64_t used; id<MTLBuffer> buffer; };
    Source sources_[kSources] = {};
    uint64_t uses_ = 0;
    id<MTLBuffer> sourceFor(uint32_t mapping, uint64_t address, size_t bytes) {
        if (!mapping)
            return [device_ newBufferWithBytesNoCopy:(void *)(uintptr_t)address length:bytes options:MTLResourceStorageModeShared deallocator:nil];
        unsigned victim = 0;
        for (unsigned i = 0; i < kSources; ++i) {
            Source &s = sources_[i];
            if (s.buffer && s.mapping == mapping && s.address == address && s.bytes == bytes) {s.used = ++uses_; return s.buffer;}
            if (!sources_[i].buffer || sources_[i].used < sources_[victim].used) victim = i;
        }
        id<MTLBuffer> buffer = [device_ newBufferWithBytesNoCopy:(void *)(uintptr_t)address length:bytes
                                                         options:MTLResourceStorageModeShared deallocator:nil];
        if (buffer) sources_[victim] = {mapping, address, bytes, ++uses_, buffer};
        return buffer;
    }

    id<MTLDevice> device_;
    Link link_;
    Reporter reporter_;
    void *scanout_ = nullptr;
    uint64_t lastTicks_ = 0;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLBuffer> target_ = nil;
    uint32_t width_ = 0, height_ = 0;
    size_t stride_ = 0;
    uint64_t frames_ = 0, failures_ = 0;
    bool strips_ = false;
    StripPlan plan_;
    uint64_t planStride_ = 0, planBytes_ = 0;  // the source pitch plan_ is for, and a source length it is known to fit
    id<MTLTexture> views_[StripPlan::kMaxStrips] = {};
    uint32_t checkStripsUs_ = 0, checkPlainUs_ = 0;
    char copyName_[20] = "cp";
};

struct Start { id<MTLDevice> device; mach_port_t service; };

static void *run(void *arg) {
    Start *start = static_cast<Start *>(arg);
    // This thread carries every frame to the screen.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY | RTLD_LOCAL);
    Reporter reporter;
    reporter.service = start->service;
    reporter.openFn = iokit ? reinterpret_cast<OpenFn>(dlsym(iokit, "IOServiceOpen")) : nullptr;
    reporter.closeFn = iokit ? reinterpret_cast<CloseFn>(dlsym(iokit, "IOServiceClose")) : nullptr;
    Link link;
    link.call = iokit ? reinterpret_cast<StructFn>(dlsym(iokit, "IOConnectCallStructMethod")) : nullptr;
    link.map = iokit ? reinterpret_cast<MapFn>(dlsym(iokit, "IOConnectMapMemory64")) : nullptr;
    reporter.mark(kMarkStarted);
    char line[64];
    if (!reporter.openFn || !reporter.closeFn || !link.call || !link.map) {
        reporter.text("NMS iokit missing");
        delete start;
        return nullptr;
    }
    // Let the compositor's own device finish coming up first, as the original plugin does. The display may still be
    // getting ready, so a failed setup is tried again (every 5 s, about two minutes).
    sleep(3);
    for (unsigned attempt = 0; attempt < 24; ++attempt) {
        if (attempt) sleep(5);
        if (!link.conn) {
            const kern_return_t rc = reporter.openFn(start->service, mach_task_self(), kHandoffOpenType, &link.conn);
            if (rc != KERN_SUCCESS || !link.conn) {
                link.conn = 0;
                snprintf(line, sizeof line, "NMS a%u open e%x", attempt, (unsigned)rc);
                reporter.text(line);
                os_log_error(scanoutLog(), "scanout: hand-off open refused rc=0x%x", (unsigned)rc);
                continue;
            }
            reporter.mark(kMarkOpened);
            if (!link.probe()) {
                reporter.text("NMS no admitted selector");
                os_log_error(scanoutLog(), "scanout: no admitted selector");
                reporter.closeFn(link.conn);
                link.conn = 0;
                continue;
            }
            reporter.mark(kMarkProbed);
        }
        @autoreleasepool {
            Server server(start->device, link, reporter);
            if (!server.open()) {
                snprintf(line, sizeof line, "NMS a%u s%d e%x sel%u %.30s", attempt, server.step, (unsigned)server.error, link.selector,
                         server.detail);
                reporter.text(line);
                continue;
            }
            reporter.mark(kMarkServing);
            // The copy in use and the self-check's times for one frame, strips/plain.
            snprintf(line, sizeof line, "NMS serving sel%u %s chk%u/%uus", link.selector, server.copyName(), server.checkStripsUs(),
                     server.checkPlainUs());
            reporter.text(line);
            uint64_t reported = 0;
            while (server.serveOne(500)) {
                // A progress line now and then: frames, failed copies, the last copy's time.
                if (server.frames() + server.failures() >= reported + 600) {
                    reported = server.frames() + server.failures();
                    snprintf(line, sizeof line, "NMS f%llu x%llu t%uus %s", (unsigned long long)server.frames(),
                             (unsigned long long)server.failures(), server.lastUs(), server.copyName());
                    reporter.text(line);
                }
            }
            snprintf(line, sizeof line, "NMS stop f%llu x%llu", (unsigned long long)server.frames(), (unsigned long long)server.failures());
            reporter.text(line);
            reporter.mark(kMarkStopped);
            break;
        }
    }
    if (link.conn) reporter.closeFn(link.conn);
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
