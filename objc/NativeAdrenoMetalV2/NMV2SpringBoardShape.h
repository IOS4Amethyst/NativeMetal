// Amethyst (Redmi Note 14 Pro+, 1220x2712 @3x) runs the D94 identity. Every status bar centres on the screen's sensor/island
// rectangle: STUIStatusBarVisualProvider_DynamicSplit / _UIStatusBarVisualProvider_DynamicSplit sensorAreaRect read
// -[UIScreen _exclusionArea] (a UISDisplaySingleRectShape, in points) on each layout. SpringBoard fills it from a table compiled
// into SpringBoard per screen type (+[UISDisplaySingleRectShape(SpringBoard) sb_displayShapeForScreenType:]); no ADT or
// MobileGestalt value reaches it, so the D94 island (bottom edge 144 px) puts the status bar below the panel's hole punch.
//
// This driver is loaded by every Metal client (SpringBoard included). Inside a UIKit process it replaces both methods with ones
// that return the hole-punch rectangle from the panel's Android overlay (config_mainBuiltInDisplayCutout
// "M 0,0 H -33 V 104 H 33 V 0 H 0 Z": centred, 66 px wide, 0..104 px). The screen-level hook works however late the bundle loads,
// because the status bar asks again on every layout. A screen without an island (original nil) is left alone. Nothing on disk
// changes. NM_V2_SB_SHAPE=0 in a process's environment turns it off.
//
// gpu29 moved the status bar (SBS h3 t0 s16: the table hook never ran, the screen hook did). The Dynamic Island does not read
// either: SBSystemApertureViewController _frameForSensorRegionInBounds: sizes it from -[SBUISystemApertureLayoutMetrics
// sensorRegionSize] (125 x 37.33 pt for subtype 2622) and places it at -minimumScreenEdgeInsets.top (14 pt), both per-subtype
// constants in SpringBoardUIServices. Both are hooked too, so the idle island is a 90 px circle centred on the hole
// (7..97 px, centre 52 px) and the status bar's exclusion rectangle is the same circle; the side insets stay as they were.
//
// gpu28a showed the status bar unmoved with only the SpringBoard table hooked (installed after SpringBoard had built its display
// context, presumably), so SpringBoard now also reports, as its [gpu client text] row, which hooks are in and how often they ran.
#pragma once
#if TARGET_OS_IPHONE && !defined(NM_V2_HOST_TEST)
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#include <atomic>
#include <dlfcn.h>
#include <mach/mach.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

@protocol NMV2RectShape
- (instancetype)initWithRect:(CGRect)rect;
@end

namespace nm_v2_sbshape {

// Panel geometry in pixels (native orientation) and its scale.
constexpr double kPanelWidthPx = 1220.0, kScale = 3.0;
// The island (and the status bar's exclusion rectangle): a kIslandPx circle whose top sits kIslandTopPx below the panel edge.
constexpr double kIslandPx = 90.0, kIslandTopPx = 13.0;   // gpu37: "fixed … lower it a little": 7 -> 13 px
// The status bar lays the time and battery out either side of the exclusion rectangle; the D94's own island width (125 pt) puts
// them where its layout was designed to (gpu30 with the 30 pt circle: "time and battery can be moved a bit further out").
// gpu31 (125 pt centred): "move it more further out", and the battery sat closer to the camera than the time, so the rectangle is
// wider and reaches further right: 130..290 pt (390..870 px) against the centre 203.3 pt.
constexpr double kExclusionLeftPx = 366.0, kExclusionWidthPx = 525.0;   // gpu32: "a bit further out again": 122..297 pt
// The status bar centres on the rectangle vertically; 6 px (2 pt) below the island lines its text up with the hole (gpu30 feedback:
// "could be lowered a little bit").
constexpr double kExclusionDropPx = 6.0;   // gpu39: "move the status bar down a little bit": top 13 -> 19 px
struct NMV2Size {double width, height;};
struct NMV2Insets {double top, left, bottom, right;};

static IMP gTableOriginal = nullptr, gScreenOriginal = nullptr, gInsetsOriginal = nullptr, gFrameOriginal = nullptr;
// gpu30: "top half of island is cut off" although _frameForSensorRegionInBounds: should give y = 2.33 pt. The last bounds it was
// given and the frame it returned (tenths of a point) go into the report, to see where the shift comes from. Only on the lock screen
// (unlocked it is right), so up to four distinct bounds/frame pairs are kept, in order of first use, not just the last.
constexpr unsigned kFrameSlots = 4;
static std::atomic<int32_t> gFrames[kFrameSlots][8];
static std::atomic<uint32_t> gFrameUsed{0};
static std::atomic<bool> gFrameLock{false};
static std::atomic<uint64_t> gFrameCalls{0};
static std::atomic<uint32_t> gInstalled{0};           // bit 0 table, 1 screen, 2 island size, 3 island inset
static std::atomic<uint64_t> gTableCalls{0}, gScreenCalls{0}, gScreenNil{0};
static std::atomic<mach_port_t> gService{MACH_PORT_NULL};
static std::atomic<void *> gController{nullptr};   // SBSystemApertureViewController lives as long as SpringBoard
static std::atomic<uint64_t> gCurtainFixes{0}, gCurtainCalls{0};
static std::atomic<double> gSensorX{0}, gSensorY{0}, gSensorW{0}, gSensorH{0};

// gpu31: the island was centred where the D94's would be on the lock screen only (top at the hole's middle) while
// _frameForSensorRegionInBounds: always gave y 2.3 pt ("SBS h31 f20 0,904:23"). The lock screen reads SpringBoard's own display
// shape (+sb_thisDeviceDisplayShape, cached once, before this bundle loads, which is why the table hook never ran: t0), so that
// accessor and the table now return the island circle itself, not the status bar's wider rectangle.
static id islandShape(void) {
    static id shape = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        Class shapeClass = NSClassFromString(@"UISDisplaySingleRectShape");
        if (!shapeClass) return;
        const CGRect circle = CGRectMake((kPanelWidthPx - kIslandPx) / 2.0 / kScale, kIslandTopPx / kScale, kIslandPx / kScale, kIslandPx / kScale);
        shape = [(id<NMV2RectShape>)[shapeClass alloc] initWithRect:circle];
    });
    return shape;
}

static IMP gThisDeviceOriginal = nullptr;
static std::atomic<uint64_t> gThisDeviceCalls{0};

static id thisDeviceShape(id self, SEL cmd) {
    id original = gThisDeviceOriginal ? ((id (*)(id, SEL))gThisDeviceOriginal)(self, cmd) : nil;
    gThisDeviceCalls.fetch_add(1, std::memory_order_relaxed);
    if (!original) return original;
    id shape = islandShape();
    return shape ? shape : original;
}

static id holeShape(void) {
    static id shape = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        Class shapeClass = NSClassFromString(@"UISDisplaySingleRectShape");
        if (!shapeClass) return;
        const CGRect hole = CGRectMake(kExclusionLeftPx / kScale, (kIslandTopPx + kExclusionDropPx) / kScale, kExclusionWidthPx / kScale,
                                       kIslandPx / kScale);
        shape = [(id<NMV2RectShape>)[shapeClass alloc] initWithRect:hole];
    });
    return shape;
}

// gpu29: touches reached IOHID (1679 reports, result 0) but SpringBoard did not respond; the only userspace change from gpu28a
// (touch fine) was the screen hook and the synchronous report (~25 IOServiceOpen round trips on the main thread, from inside a
// layout). Reporting now runs once, 20 s after install, on a background queue, and nothing in a hook blocks.
//
// One line into this process's [gpu client text] row: the accelerator refuses 0x4147xxxx opens but records 0x7fff (start a line)
// and 0x7000|c (a character) from processes other than the render server.
// gpu33 photos: the island is drawn at the stock D94 place (top 14 pt, about 37 pt tall, below the hole) on the lock screen and
// in apps, although every frame SpringBoard computed through the hooks was y 2.3 pt. The second line is what is on screen: up to
// three visible views under the aperture controller's view whose class name has Container, Curtain or Jindo in it, in screen
// points (x,y,w,h), each prefixed with the class name's last letter before "View", e.g. "SBV r155,2,30,30 n147,14,125,37".
static char gViewLine[64], gNameLine[64];
static std::atomic<bool> gViewLineReady{false};

static void collectViews(void) {    // main queue
    id controller = (__bridge id)gController.load(std::memory_order_relaxed);
    if (!controller) return;
    using IdFn = id (*)(id, SEL);
    using RectFn = CGRect (*)(id, SEL);
    using ConvFn = CGRect (*)(id, SEL, CGRect, id);
    using BoolFn = BOOL (*)(id, SEL);
    using DblFn = double (*)(id, SEL);
    id root = ((IdFn)objc_msgSend)(controller, sel_registerName("view"));
    if (!root) return;
    char line[64];
    int n = snprintf(line, sizeof line, "SBV");
    unsigned found = 0, seen = 0;
    id stack[64];
    unsigned depth = 0;
    stack[depth++] = root;
    while (depth && seen < 400) {
        id v = stack[--depth];
        ++seen;
        const char *name = object_getClassName(v);
        const bool hidden = ((BoolFn)objc_msgSend)(v, sel_registerName("isHidden")) || ((DblFn)objc_msgSend)(v, sel_registerName("alpha")) <= 0.01;
        if (hidden) continue;
        if (found < 3 && (strstr(name, "Container") || strstr(name, "Curtain") || strstr(name, "Jindo"))) {
            const CGRect b = ((RectFn)objc_msgSend)(v, sel_registerName("bounds"));
            const CGRect r = ((ConvFn)objc_msgSend)(v, sel_registerName("convertRect:toView:"), b, nil);
            const char *end = strstr(name, "View");
            const char tag = end && end > name ? end[-1] : name[strlen(name) - 1];
            if (r.size.width >= 1 && r.size.height >= 1 && n > 0 && n < (int)sizeof line - 1) {
                if (tag == 'n' && !gNameLine[0]) {
                    id parent = ((IdFn)objc_msgSend)(v, sel_registerName("superview"));
                    snprintf(gNameLine, sizeof gNameLine, "SBN %s<%s", name, parent ? object_getClassName(parent) : "-");
                }
                n += snprintf(line + n, sizeof line - n, " %c%d,%d,%d,%d/%d,%d", tag, (int)r.origin.x, (int)r.origin.y, (int)r.size.width,
                              (int)r.size.height, (int)b.size.width, (int)b.size.height);
                ++found;
            }
        }
        id subs = ((IdFn)objc_msgSend)(v, sel_registerName("subviews"));
        const NSUInteger count = subs ? [(NSArray *)subs count] : 0;
        for (NSUInteger i = count; i > 0 && depth < 64; --i) stack[depth++] = [(NSArray *)subs objectAtIndex:i - 1];
    }
    snprintf(gViewLine, sizeof gViewLine, "%s", line);
    gViewLineReady.store(true, std::memory_order_release);
}

static void sendLine(const char *line);

// The controller's two curtains, by its own fields: viewWillLayoutSubviews gives both the sensor frame. The second one is in the curtain
// scene's window, which the bounded walks may never reach.
static id controllerCurtain(unsigned which) {
    id controller = (__bridge id)gController.load(std::memory_order_relaxed);
    Class cls = objc_getClass("SBSystemApertureViewController");
    if (!controller || !cls) return nil;
    Ivar field = class_getInstanceVariable(cls, which ? "_highLevelMagiciansCurtainView" : "_magiciansCurtainView");
    return field ? object_getIvar(controller, field) : nil;
}

// "SBC a188,4,30,30w1h0 b156,13,94,36w1h0": both curtains in window points, whether each has a window and is hidden.
static char gCurtainLine[64];
static std::atomic<bool> gCurtainLineReady{false};
static void collectCurtains(void) {    // main queue
    using IdFn = id (*)(id, SEL);
    using RectFn = CGRect (*)(id, SEL);
    using ConvFn = CGRect (*)(id, SEL, CGRect, id);
    using BoolFn = BOOL (*)(id, SEL);
    char line[64];
    int n = snprintf(line, sizeof line, "SBC");
    for (unsigned i = 0; i < 2 && n > 0 && n < (int)sizeof line; ++i) {
        id v = controllerCurtain(i);
        if (!v) {n += snprintf(line + n, sizeof line - n, " %c-", (int)('a' + i)); continue;}
        const CGRect b = ((RectFn)objc_msgSend)(v, sel_registerName("bounds"));
        const CGRect f = ((ConvFn)objc_msgSend)(v, sel_registerName("convertRect:toView:"), b, nil);
        n += snprintf(line + n, sizeof line - n, " %c%d,%d,%d,%dw%dh%d", (int)('a' + i), (int)f.origin.x, (int)f.origin.y, (int)f.size.width,
                      (int)f.size.height, ((IdFn)objc_msgSend)(v, sel_registerName("window")) ? 1 : 0,
                      ((BoolFn)objc_msgSend)(v, sel_registerName("isHidden")) ? 1 : 0);
    }
    snprintf(gCurtainLine, sizeof gCurtainLine, "%s", line);
    gCurtainLineReady.store(true, std::memory_order_release);
}

// kaud90 photo: while an app records, a black bar of the D94 island's size and place (about 125 x 37 pt at y 14) with the orange dot shows
// below the hole. kaud95: both curtains were on the hole and it was still there. These lines name what is on screen there, by the size on
// screen (a layer may be scaled): "SBP" for anything 60..170 x 20..60 pt whose top is 2..30 pt down near the middle, "SBO" for anything
// 3..12 pt big there (the dot), each with its class, its superlayer's class and its rectangle. "SBQ w<windows> l<layers> c<1: a limit was
// reached> p<bars> o<dots>" says how much was looked at, so that nothing found means something.
constexpr unsigned kFoundLines = 12;    // the count, four bars, two dots, five layers of the above-blanking window
static char gFound[kFoundLines][64];
static std::atomic<unsigned> gFoundUsed{0};
static std::atomic<unsigned> gDotsSeen{0};    // main queue writes
static id gStockBar = nil;    // main queue: the outermost layer with about the D94 island's rectangle in the last search

static const char *shortName(id layer) {
    if (!layer) return "-";
    id owner = ((id (*)(id, SEL))objc_msgSend)(layer, sel_registerName("delegate"));
    const char *name = object_getClassName(owner ? owner : layer);
    for (const char *prefix : {"SBSystemAperture", "SBRecordingIndicator"})
        if (const char *cut = strstr(name, prefix)) return cut + strlen(prefix);
    return name;
}

static void collectPills(void) {    // main queue
    Class windowClass = objc_getClass("UIWindow");
    if (!windowClass) return;
    using IdFn = id (*)(id, SEL);
    using RectFn = CGRect (*)(id, SEL);
    using ConvFn = CGRect (*)(id, SEL, CGRect, id);
    using BoolFn = BOOL (*)(id, SEL);
    using FloatFn = float (*)(id, SEL);
    NSArray *windows = ((NSArray * (*)(Class, SEL, BOOL, BOOL))objc_msgSend)(
        windowClass, sel_registerName("allWindowsIncludingInternalWindows:onlyVisibleWindows:"), YES, NO);
    unsigned bars = 0, dots = 0, total = 0, count = 0, line = 1;
    bool limit = false;
    gStockBar = nil;
    id stack[128];
    for (id window in windows) {
        ++count;
        unsigned depth = 0, seen = 0;
        stack[depth++] = ((IdFn)objc_msgSend)(window, sel_registerName("layer"));
        while (depth) {
            if (seen >= 2500 || total >= 15000) {limit = true; break;}
            id layer = stack[--depth];
            ++seen;
            ++total;
            if (((BoolFn)objc_msgSend)(layer, sel_registerName("isHidden")) || ((FloatFn)objc_msgSend)(layer, sel_registerName("opacity")) <= 0.01f) continue;
            const CGRect b = ((RectFn)objc_msgSend)(layer, sel_registerName("bounds"));
            if (b.size.width >= 1 && b.size.width <= 600 && b.size.height >= 1 && b.size.height <= 200) {
                const CGRect r = ((ConvFn)objc_msgSend)(layer, sel_registerName("convertRect:toLayer:"), b, nil);
                const double w = r.size.width, h = r.size.height, middle = r.origin.x + w / 2;
                const bool near = middle >= 150 && middle <= 260;
                const bool bar = near && w >= 60 && w <= 170 && h >= 20 && h <= 60 && r.origin.y >= 2 && r.origin.y < 30;
                const bool dot = near && w >= 3 && w <= 12 && h >= 3 && h <= 12 && r.origin.y >= 5 && r.origin.y < 50;
                // The photo: about 125 x 33..37 pt, centred, its top 11..14 pt down.
                if (!gStockBar && bar && w >= 112 && w <= 138 && h >= 28 && h <= 44 && r.origin.y >= 7 && r.origin.y <= 20 && middle >= 197 && middle <= 210)
                    gStockBar = layer;
                if (bar || dot) {
                    char one[64];
                    snprintf(one, sizeof one, "%s %.20s<%.14s %d,%d,%d,%d", bar ? "SBP" : "SBO", shortName(layer),
                             shortName(((IdFn)objc_msgSend)(layer, sel_registerName("superlayer"))), (int)r.origin.x, (int)r.origin.y, (int)w, (int)h);
                    unsigned &n = bar ? bars : dots;
                    bool known = false;
                    for (unsigned i = 1; i < line; ++i) known = known || !strcmp(gFound[i], one);
                    if (!known && n < (bar ? 4u : 2u) && line < kFoundLines) snprintf(gFound[line++], sizeof gFound[0], "%s", one);
                    if (!known) ++n;
                }
            }
            NSArray *subs = (NSArray *)((IdFn)objc_msgSend)(layer, sel_registerName("sublayers"));
            const NSUInteger children = subs ? [subs count] : 0;
            for (NSUInteger i = children; i > 0; --i) {
                if (depth >= 128) {limit = true; break;}
                stack[depth++] = [subs objectAtIndex:i - 1];
            }
        }
    }
    // What the above-blanking window holds (see clearAboveBlanking), in its own units: "SBR <class> <rectangle>".
    if (Class above = objc_getClass("SBRecordingIndicatorAboveBlankingWindow"))
        for (id window in windows) {
            if (object_getClass(window) != above) continue;
            unsigned depth = 0, seen = 0;
            stack[depth++] = ((IdFn)objc_msgSend)(window, sel_registerName("layer"));
            while (depth && seen++ < 40 && line < kFoundLines) {
                id layer = stack[--depth];
                const CGRect b = ((RectFn)objc_msgSend)(layer, sel_registerName("bounds"));
                const CGRect r = ((ConvFn)objc_msgSend)(layer, sel_registerName("convertRect:toLayer:"), b, nil);
                snprintf(gFound[line++], sizeof gFound[0], "SBR %.30s%s %d,%d,%d,%d", shortName(layer),
                         ((BoolFn)objc_msgSend)(layer, sel_registerName("isHidden")) ? "-" : "", (int)r.origin.x, (int)r.origin.y, (int)r.size.width,
                         (int)r.size.height);
                NSArray *subs = (NSArray *)((IdFn)objc_msgSend)(layer, sel_registerName("sublayers"));
                for (NSUInteger i = subs ? [subs count] : 0; i > 0 && depth < 128; --i) stack[depth++] = [subs objectAtIndex:i - 1];
            }
        }
    snprintf(gFound[0], sizeof gFound[0], "SBQ w%u l%u c%d p%u o%u", count, total, limit ? 1 : 0, bars, dots);
    gFoundUsed.store(line, std::memory_order_release);
    gDotsSeen.store(dots, std::memory_order_release);
}

static void report(void) {
    // The kernel keeps 63 characters per process: hooks, frame calls, then per distinct pair the bounds' y and height (whole points)
    // and the frame's y (tenths of a point), e.g. "SBS h31 f40 0,904:23 -41,904:23".
    char line[64];
    int n = snprintf(line, sizeof line, "SBS h%u f%llu d%llu c%llu/%llu", gInstalled.load(), (unsigned long long)gFrameCalls.load(),
                     (unsigned long long)gThisDeviceCalls.load(), (unsigned long long)gCurtainFixes.load(),
                     (unsigned long long)gCurtainCalls.load());
    const uint32_t used = gFrameUsed.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < used && n > 0 && n < (int)sizeof line; ++i) {
        auto &f = gFrames[i];
        n += snprintf(line + n, sizeof line - n, " %d,%d:%d", f[1].load() / 10, f[3].load() / 10, f[5].load());
    }
    sendLine(line);
}

static void sendLine(const char *line) {
    const mach_port_t service = gService.load(std::memory_order_acquire);
    if (service == MACH_PORT_NULL) return;
    using OpenFn = kern_return_t (*)(mach_port_t, task_port_t, uint32_t, mach_port_t *);
    using CloseFn = kern_return_t (*)(mach_port_t);
    static void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY | RTLD_LOCAL);
    static OpenFn openFn = iokit ? reinterpret_cast<OpenFn>(dlsym(iokit, "IOServiceOpen")) : nullptr;
    static CloseFn closeFn = iokit ? reinterpret_cast<CloseFn>(dlsym(iokit, "IOServiceClose")) : nullptr;
    if (!openFn || !closeFn) return;
    auto send = [&](uint32_t v) {
        mach_port_t c = MACH_PORT_NULL;
        if (openFn(service, mach_task_self(), 0x41470000u | v, &c) == KERN_SUCCESS && c != MACH_PORT_NULL) closeFn(c);
    };
    send(0x7fff);
    for (const char *p = line; *p; ++p) send(0x7000u | (uint8_t)*p);
}

// Rounds for the whole session, the first at 20 s: the counters, the views, the curtains and what is on screen around the hole, taken
// together, then sent one line every 2.5 s, because the log keeps one line per process and samples it every 2 s. Collecting is a short
// walk on the main queue; sending stays off it.
static void pinAllCurtains(void);
static void reportRound(void);
static std::atomic<bool> gStepping{false};    // runStep

static void reportLine(unsigned index) {    // utility queue
    const unsigned found = gFoundUsed.load(std::memory_order_acquire);
    if (gStepping.load()) {}    // the row belongs to the steps (runStep)
    else if (index == 0) report();
    else if (index == 1 && gViewLineReady.load(std::memory_order_acquire)) sendLine(gViewLine);
    else if (index == 2 && gCurtainLineReady.load(std::memory_order_acquire)) sendLine(gCurtainLine);
    else if (index >= 3 && index - 3 < found) sendLine(gFound[index - 3]);
    const bool last = index >= 2 && index - 2 >= found;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * (int64_t)NSEC_PER_SEC / 2), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        if (last) reportRound();
        else reportLine(index + 1);
    });
}

static void reportRound(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
        collectViews();
        collectCurtains();
        collectPills();
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{reportLine(0);});
    });
}

static void reportLater(void) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * (int64_t)NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0),
                   ^{reportRound();});
}

static void pinAgain(void) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        pinAllCurtains();
        pinAgain();
    });
}

static void startPinning(void) {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    for (int64_t seconds : {1, 5, 12, 20})
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, seconds * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{pinAllCurtains();});
    pinAgain();
}

static void rememberFrame(CGRect in, CGRect out) {
    const int32_t v[8] = {int32_t(in.origin.x * 10), int32_t(in.origin.y * 10), int32_t(in.size.width * 10), int32_t(in.size.height * 10),
                          int32_t(out.origin.x * 10), int32_t(out.origin.y * 10), int32_t(out.size.width * 10), int32_t(out.size.height * 10)};
    if (gFrameLock.exchange(true, std::memory_order_acquire)) return;    // never wait inside a layout; a skipped sample is fine
    const uint32_t used = gFrameUsed.load(std::memory_order_relaxed);
    bool seen = false;
    for (uint32_t i = 0; i < used && !seen; ++i) {
        seen = true;
        for (unsigned k = 0; k < 8; ++k) seen = seen && gFrames[i][k].load(std::memory_order_relaxed) == v[k];
    }
    if (!seen && used < kFrameSlots) {
        for (unsigned k = 0; k < 8; ++k) gFrames[used][k].store(v[k], std::memory_order_relaxed);
        gFrameUsed.store(used + 1, std::memory_order_release);
    }
    gFrameLock.store(false, std::memory_order_release);
}

static void pinCurtainsSoon(void);
static CGRect sensorFrame(id self, SEL cmd, CGRect bounds) {
    gController.store((__bridge void *)self, std::memory_order_relaxed);
    const CGRect frame = gFrameOriginal ? ((CGRect (*)(id, SEL, CGRect))gFrameOriginal)(self, cmd, bounds) : CGRect{};
    gFrameCalls.fetch_add(1, std::memory_order_relaxed);
    rememberFrame(bounds, frame);
    gSensorX.store(frame.origin.x, std::memory_order_relaxed);
    gSensorY.store(frame.origin.y, std::memory_order_relaxed);
    gSensorW.store(frame.size.width, std::memory_order_relaxed);
    gSensorH.store(frame.size.height, std::memory_order_release);
    pinCurtainsSoon();
    return frame;
}

static id tableShape(id self, SEL cmd, long long screenType) {
    id original = gTableOriginal ? ((id (*)(id, SEL, long long))gTableOriginal)(self, cmd, screenType) : nil;
    gTableCalls.fetch_add(1, std::memory_order_relaxed);
    if (!original) return original;
    id shape = islandShape();
    return shape ? shape : original;
}

static id screenExclusionArea(id self, SEL cmd) {
    id original = gScreenOriginal ? ((id (*)(id, SEL))gScreenOriginal)(self, cmd) : nil;
    gScreenCalls.fetch_add(1, std::memory_order_relaxed);
    if (!original) gScreenNil.fetch_add(1, std::memory_order_relaxed);
    if (!original) return original;
    id shape = holeShape();
    return shape ? shape : original;
}

static NMV2Size islandSize(id, SEL) {return {kIslandPx / kScale, kIslandPx / kScale};}

static NMV2Insets islandInsets(id self, SEL cmd) {
    NMV2Insets insets = gInsetsOriginal ? ((NMV2Insets (*)(id, SEL))gInsetsOriginal)(self, cmd) : NMV2Insets{};
    insets.top = kIslandTopPx / kScale;
    return insets;
}

// The orange or green dot is centred on this rectangle: on the D94 between the two sensors inside its island (36 pt from the island's left
// edge, 9 pt wide, at the stock height). The hole has no such gap, so it goes right beside the island circle, level with it.
static CGRect besideIsland(id, SEL) {
    return CGRectMake((kPanelWidthPx + kIslandPx) / 2.0 / kScale + 4.0, kIslandTopPx / kScale, 9.0, kIslandPx / kScale);
}

static bool wanted(void) {
    const char *env = getenv("NM_V2_SB_SHAPE");
    return !(env && env[0] == '0') && objc_getClass("UIScreen");
}

// gpu34: "SBV n156,13,94,36 r188,2,30,29": the island container sits on the hole, but _SBSystemApertureMagiciansCurtainView (the
// black curtain SpringBoard keeps under the sensor) is 94 x 36 pt at y 13, the pill in the photos. viewWillLayoutSubviews sets it
// to the (hooked) sensor frame, so something else resizes it later. Its frame setters are overridden on that class only (UIView
// itself is untouched): after any change it is put back on the last sensor frame, converted from the controller's view.
static IMP gCurtainSetFrame = nullptr, gCurtainSetBounds = nullptr, gCurtainSetCenter = nullptr;

// gpu36: "SBN _SBSystemApertureMagiciansCurtainView<UIView" with c0/0: the curtain got its stock frame before this bundle loaded
// and no setter ran afterwards, so waiting for a setter is not enough. The target is the island circle in window (= screen) points,
// which needs neither the controller nor a sensor-frame call; curtains are also found by walking every window and pinned directly.
static void pinCurtain(id view) {
    gCurtainCalls.fetch_add(1, std::memory_order_relaxed);
    static thread_local bool busy = false;
    if (busy || !gCurtainSetFrame) return;
    using IdFn = id (*)(id, SEL);
    using RectFn = CGRect (*)(id, SEL);
    using ConvFn = CGRect (*)(id, SEL, CGRect, id);
    id parent = ((IdFn)objc_msgSend)(view, sel_registerName("superview"));
    if (!parent || !((IdFn)objc_msgSend)(view, sel_registerName("window"))) return;
    const CGRect island = CGRectMake((kPanelWidthPx - kIslandPx) / 2.0 / kScale, kIslandTopPx / kScale, kIslandPx / kScale,
                                     kIslandPx / kScale);
    const CGRect target = ((ConvFn)objc_msgSend)(parent, sel_registerName("convertRect:fromView:"), island, nil);
    const CGRect now = ((RectFn)objc_msgSend)(view, sel_registerName("frame"));
    auto near = [](double a, double b) {return a - b < 0.5 && b - a < 0.5;};
    if (near(now.origin.x, target.origin.x) && near(now.origin.y, target.origin.y) && near(now.size.width, target.size.width) &&
        near(now.size.height, target.size.height))
        return;
    busy = true;
    ((void (*)(id, SEL, CGRect))gCurtainSetFrame)(view, sel_registerName("setFrame:"), target);
    busy = false;
    gCurtainFixes.fetch_add(1, std::memory_order_relaxed);
}

// Main queue: the controller's own two, whatever window they are in.
static void pinControllerCurtains(void) {
    for (unsigned i = 0; i < 2; ++i)
        if (id curtain = controllerCurtain(i)) pinCurtain(curtain);
}

// After a layout asked for the sensor frame: once it is over, and again when a curtain that had no window yet has moved into one. One
// pair at a time.
static void pinCurtainsSoon(void) {
    static std::atomic<bool> waiting{false};
    if (waiting.exchange(true)) return;
    dispatch_async(dispatch_get_main_queue(), ^{pinControllerCurtains();});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)NSEC_PER_SEC / 2), dispatch_get_main_queue(), ^{
        waiting.store(false);
        pinControllerCurtains();
    });
}

// Test images only (file island-steps beside the driver's binary): where does the black bar come from? kaud97 hid the island, both curtains
// and the curtain window one by one and the bar stayed, so it is not one of SpringBoard's own pieces. SpringBoard's windows also host every
// other process's scenes: from when a recording's dot shows, each visible window is hidden for 3 s and shown for 2 s, so the person sees at
// which one the bar goes. The log gets "SBW <number>/<of> <window class>.<its scene's class>". Runs again for the next recording.
static void setLayerHidden(id view, BOOL hidden) {
    id layer = view ? ((id (*)(id, SEL))objc_msgSend)(view, sel_registerName("layer")) : nil;
    if (layer) ((void (*)(id, SEL, BOOL))objc_msgSend)(layer, sel_registerName("setHidden:"), hidden);
}
static bool layerHidden(id view) {
    id layer = ((id (*)(id, SEL))objc_msgSend)(view, sel_registerName("layer"));
    return layer && ((BOOL (*)(id, SEL))objc_msgSend)(layer, sel_registerName("isHidden"));
}
static void waitForRecording(void);
static NSArray *gStepWindows = nil;    // main queue
static void runStep(unsigned step) {    // main queue; from 0
    if (step == 0)
        gStepWindows = ((NSArray * (*)(Class, SEL, BOOL, BOOL))objc_msgSend)(
            objc_getClass("UIWindow"), sel_registerName("allWindowsIncludingInternalWindows:onlyVisibleWindows:"), YES, YES);
    const unsigned count = (unsigned)[gStepWindows count];
    if (step >= count) {
        gStepWindows = nil;
        gStepping.store(false);
        waitForRecording();
        return;
    }
    id window = [gStepWindows objectAtIndex:step];
    if (layerHidden(window)) {runStep(step + 1); return;}
    setLayerHidden(window, YES);
    id scene = ((id (*)(id, SEL))objc_msgSend)(window, sel_registerName("windowScene"));
    char line[64];
    snprintf(line, sizeof line, "SBW %u/%u %.30s.%.16s", step, count, object_getClassName(window), scene ? object_getClassName(scene) : "-");
    NSString *text = [NSString stringWithUTF8String:line];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{sendLine([text UTF8String]);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        setLayerHidden(window, NO);
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{runStep(step + 1);});
    });
}
static void waitForRecording(void) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        static bool ended = true;
        collectPills();
        const bool recording = gDotsSeen.load(std::memory_order_acquire) > 1;
        if (!recording) ended = true;
        if (!recording || !ended) {waitForRecording(); return;}
        ended = false;
        gStepping.store(true);
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{runStep(0);});
    });
}
static bool stepsWanted(void) {
    Dl_info info = {};
    if (!dladdr((const void *)&gStepping, &info) || !info.dli_fname) return false;
    char path[1024];
    snprintf(path, sizeof path, "%s", info.dli_fname);
    char *slash = strrchr(path, '/');
    if (!slash || (size_t)(slash - path) + sizeof "/island-steps" > sizeof path) return false;
    strcpy(slash, "/island-steps");
    return access(path, R_OK) == 0;
}

// Test images only, in every other UIKit process that loads the driver: every 2 s look for a layer with the D94 island's rectangle and hide
// it; the process's row in the log then names it. Voice Memos also reports when there is none.
static void searchApp(unsigned round) {    // main queue
    static char hidden[64] = "";    // stays the process's row once something was hidden
    collectPills();
    if (gStockBar) {
        const CGRect b = ((CGRect (*)(id, SEL))objc_msgSend)(gStockBar, sel_registerName("bounds"));
        const CGRect r = ((CGRect (*)(id, SEL, CGRect, id))objc_msgSend)(gStockBar, sel_registerName("convertRect:toLayer:"), b, nil);
        snprintf(hidden, sizeof hidden, "SBH %.20s<%.14s %d,%d,%d,%d", shortName(gStockBar),
                 shortName(((id (*)(id, SEL))objc_msgSend)(gStockBar, sel_registerName("superlayer"))), (int)r.origin.x, (int)r.origin.y,
                 (int)r.size.width, (int)r.size.height);
        ((void (*)(id, SEL, BOOL))objc_msgSend)(gStockBar, sel_registerName("setHidden:"), YES);
    }
    const char *prog = getprogname();
    const bool memos = prog && !strcmp(prog, "VoiceMemos");
    if (gStockBar || (round % 5 == 0 && (hidden[0] || memos))) {
        const unsigned found = gFoundUsed.load(std::memory_order_acquire);
        NSString *text = [NSString stringWithUTF8String:hidden[0] ? hidden : gFound[(round / 5) % (found ? found : 1)]];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{sendLine([text UTF8String]);});
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{searchApp(round + 1);});
}

// Main queue: every curtain in every window (internal ones too) is pinned; the walk is bounded, per window.
static void pinAllCurtains(void) {
    pinControllerCurtains();
    Class windowClass = objc_getClass("UIWindow");
    Class curtainClass = objc_getClass("_SBSystemApertureMagiciansCurtainView");
    if (!windowClass || !curtainClass) return;
    using AllFn = id (*)(id, SEL, BOOL, BOOL);
    using IdFn = id (*)(id, SEL);
    id windows = ((AllFn)objc_msgSend)((id)windowClass, sel_registerName("allWindowsIncludingInternalWindows:onlyVisibleWindows:"), YES, NO);
    if (!windows) return;
    for (id window in (NSArray *)windows) {
        id stack[128];
        unsigned depth = 0, seen = 0;
        stack[depth++] = window;
        while (depth && seen < 3000) {
            id v = stack[--depth];
            ++seen;
            if (object_getClass(v) == curtainClass) {
                pinCurtain(v);
                continue;
            }
            id subs = ((IdFn)objc_msgSend)(v, sel_registerName("subviews"));
            const NSUInteger count = subs ? [(NSArray *)subs count] : 0;
            for (NSUInteger i = count; i > 0 && depth < 128; --i) stack[depth++] = [(NSArray *)subs objectAtIndex:i - 1];
        }
    }
}

static void curtainSetFrame(id self, SEL cmd, CGRect r) {((void (*)(id, SEL, CGRect))gCurtainSetFrame)(self, cmd, r); pinCurtain(self);}
static void curtainSetBounds(id self, SEL cmd, CGRect r) {((void (*)(id, SEL, CGRect))gCurtainSetBounds)(self, cmd, r); pinCurtain(self);}
static void curtainSetCenter(id self, SEL cmd, CGPoint p) {((void (*)(id, SEL, CGPoint))gCurtainSetCenter)(self, cmd, p); pinCurtain(self);}

// The black bar below the hole while an app records (kaud90 to kaud98): SBRecordingIndicatorAboveBlankingWindow, a second recording
// indicator SpringBoard keeps above everything, for while the display is blanked, drawn for the D94 island. kaud98 hid SpringBoard's
// windows one by one; the bar went with this one. The usual dot, in its own window, stays, so this one is made clear.
static IMP gAboveSetHidden = nullptr, gAboveLayout = nullptr;
static void clearAboveBlanking(id window) {
    id layer = ((id (*)(id, SEL))objc_msgSend)(window, sel_registerName("layer"));
    if (layer && ((float (*)(id, SEL))objc_msgSend)(layer, sel_registerName("opacity")) > 0.0f)
        ((void (*)(id, SEL, float))objc_msgSend)(layer, sel_registerName("setOpacity:"), 0.0f);
}
static void aboveSetHidden(id self, SEL cmd, BOOL hidden) {
    ((void (*)(id, SEL, BOOL))gAboveSetHidden)(self, cmd, hidden);
    clearAboveBlanking(self);
}
static void aboveLayout(id self, SEL cmd) {
    ((void (*)(id, SEL))gAboveLayout)(self, cmd);
    clearAboveBlanking(self);
}

// Override on cls only: add the method if cls inherits it, else swap cls's own implementation. Returns the one to call through.
static IMP overrideOn(Class cls, const char *name, IMP imp) {
    SEL sel = sel_registerName(name);
    Method m = class_getInstanceMethod(cls, sel);
    if (!m) return nullptr;
    IMP inherited = method_getImplementation(m);
    if (class_addMethod(cls, sel, imp, method_getTypeEncoding(m))) return inherited;
    return method_setImplementation(m, imp);
}

static void installHooks(void) {
    static std::atomic<bool> done{false};
    if (done.exchange(true) || !wanted()) return;
    uint32_t bits = 0;
    if (Class shapeClass = objc_getClass("UISDisplaySingleRectShape")) {
        if (Method m = class_getClassMethod(shapeClass, sel_registerName("sb_displayShapeForScreenType:"))) {
            gTableOriginal = method_setImplementation(m, (IMP)tableShape);
            bits |= 1;
        }
        if (Method m = class_getClassMethod(shapeClass, sel_registerName("sb_thisDeviceDisplayShape"))) {
            gThisDeviceOriginal = method_setImplementation(m, (IMP)thisDeviceShape);
            bits |= 32;
        }
    }
    if (Class screen = objc_getClass("UIScreen")) {
        if (Method m = class_getInstanceMethod(screen, sel_registerName("_exclusionArea"))) {
            gScreenOriginal = method_setImplementation(m, (IMP)screenExclusionArea);
            bits |= 2;
        }
    }
    if (Class metrics = objc_getClass("SBUISystemApertureLayoutMetrics")) {
        if (Method m = class_getInstanceMethod(metrics, sel_registerName("sensorRegionSize"))) {
            method_setImplementation(m, (IMP)islandSize);
            bits |= 4;
        }
        if (Method m = class_getInstanceMethod(metrics, sel_registerName("minimumScreenEdgeInsets"))) {
            gInsetsOriginal = method_setImplementation(m, (IMP)islandInsets);
            bits |= 8;
        }
        if (Method m = class_getInstanceMethod(metrics, sel_registerName("interSensorRegionInWindowSpace"))) {
            method_setImplementation(m, (IMP)besideIsland);
            bits |= 128;
        }
    }
    if (Class controller = objc_getClass("SBSystemApertureViewController")) {
        if (Method m = class_getInstanceMethod(controller, sel_registerName("_frameForSensorRegionInBounds:"))) {
            gFrameOriginal = method_setImplementation(m, (IMP)sensorFrame);
            bits |= 16;
        }
    }
    if (Class curtainClass = objc_getClass("_SBSystemApertureMagiciansCurtainView")) {
        gCurtainSetFrame = overrideOn(curtainClass, "setFrame:", (IMP)curtainSetFrame);
        gCurtainSetBounds = overrideOn(curtainClass, "setBounds:", (IMP)curtainSetBounds);
        gCurtainSetCenter = overrideOn(curtainClass, "setCenter:", (IMP)curtainSetCenter);
        if (gCurtainSetFrame && gCurtainSetBounds && gCurtainSetCenter) bits |= 64;
    }
    if (Class above = objc_getClass("SBRecordingIndicatorAboveBlankingWindow")) {
        gAboveSetHidden = overrideOn(above, "setHidden:", (IMP)aboveSetHidden);
        gAboveLayout = overrideOn(above, "layoutSubviews", (IMP)aboveLayout);
        if (gAboveSetHidden && gAboveLayout) bits |= 256;
    }
    gInstalled.store(bits, std::memory_order_release);
}

// gpu37 photo: a second, rounder corner inside the panel's. UIKit takes the display corner radius from its per-screen-type table
// (D94: about 62 pt), and concentric/glass UI and SpringBoard's app clipping round to it; the panel's corners are 104 px
// (FrameworksOverlayAmethyst rounded_corner_radius_top/bottom), 34.67 pt. Both UIScreen accessors return that in every UIKit
// process that loads this bundle; a screen reporting 0 (no rounded corners, e.g. an external display) is left alone.
constexpr double kPanelCornerPx = 104.0;
static IMP gCornerOriginal = nullptr, gCornerIgnoringZoomOriginal = nullptr;
static double cornerRadius(id self, SEL cmd) {
    const double original = gCornerOriginal ? ((double (*)(id, SEL))gCornerOriginal)(self, cmd) : 0;
    return original > 0 ? kPanelCornerPx / kScale : original;
}
static double cornerRadiusIgnoringZoom(id self, SEL cmd) {
    const double original = gCornerIgnoringZoomOriginal ? ((double (*)(id, SEL))gCornerIgnoringZoomOriginal)(self, cmd) : 0;
    return original > 0 ? kPanelCornerPx / kScale : original;
}
static void installCornerHooks(void) {
    static std::atomic<bool> done{false};
    if (done.exchange(true) || !wanted()) return;
    Class screen = objc_getClass("UIScreen");
    if (Method m = class_getInstanceMethod(screen, sel_registerName("_displayCornerRadius")))
        gCornerOriginal = method_setImplementation(m, (IMP)cornerRadius);
    if (Method m = class_getInstanceMethod(screen, sel_registerName("_displayCornerRadiusIgnoringZoom")))
        gCornerIgnoringZoomOriginal = method_setImplementation(m, (IMP)cornerRadiusIgnoringZoom);
}

// The lock screen's glass clock is drawn by SwiftUI through RenderBox in SpringBoard. It was missing in every image in which SpringBoard had
// the GPU (kaud17 to kaud34, kaud64) and there in those in which it had none (kaud50 to kaud63), where RenderBox draws with the CPU. What
// goes wrong on the GPU is not known. RenderBox has a switch for this, RB_DISABLE_GPU, read once at its first use; when that was before
// this bundle came, its two questions for a device are answered the same way. The rest of SpringBoard keeps the GPU.
// NM_V2_SB_RB_GPU=1 leaves RenderBox alone.
static id noRenderBoxDevice(id, SEL) {return nil;}
static BOOL renderBoxUnsupported(id, SEL) {return NO;}
static void keepRenderBoxOnCpu(void) {
    const char *env = getenv("NM_V2_SB_RB_GPU");
    if (env && env[0] == '1') return;
    (void)setenv("RB_DISABLE_GPU", "1", 1);
    Class device = objc_getClass("RBDevice");
    if (!device) return;    // not loaded yet: it will read the switch
    if (Method m = class_getClassMethod(device, sel_registerName("sharedDefaultDevice"))) method_setImplementation(m, (IMP)noRenderBoxDevice);
    if (Method m = class_getClassMethod(device, sel_registerName("isSupported"))) method_setImplementation(m, (IMP)renderBoxUnsupported);
}

// Earliest point: the bundle's load.
__attribute__((constructor)) static void installAtLoad(void) {
    installCornerHooks();
    const char *prog = getprogname();
    if (prog && !strcmp(prog, "SpringBoard")) {
        keepRenderBoxOnCpu();
        installHooks();
        // Not only from deviceCreated: kaud51-53 showed the stock curtain next to the hooked island, and no driver row from
        // SpringBoard. The curtain gets its frame before this bundle loads, so without these walks it stays at the D94 place.
        if (gInstalled.load(std::memory_order_acquire)) startPinning();
    } else if (wanted() && stepsWanted()) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{searchApp(0);});
    }
}

// The device's creation: the accelerator connection exists, so SpringBoard can report.
static void deviceCreated(mach_port_t service) {
    const char *prog = getprogname();
    mach_port_t expected = MACH_PORT_NULL;
    if (!prog || strcmp(prog, "SpringBoard")) {
        if (service != MACH_PORT_NULL) (void)gService.compare_exchange_strong(expected, service);    // searchApp
        return;
    }
    installHooks();
    startPinning();
    if (service != MACH_PORT_NULL && gService.compare_exchange_strong(expected, service)) {
        reportLater();
        if (stepsWanted())
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{waitForRecording();});
    }
}

}  // namespace nm_v2_sbshape
#endif
