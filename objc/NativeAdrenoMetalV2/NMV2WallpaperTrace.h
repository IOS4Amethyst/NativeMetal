// Test images only (file trace-steps in the driver's bundle). Safari's tab view makes its window clear and asks SpringBoard for a
// blurred home wallpaper behind it; on amethyst (kaud60) there is black instead. SBApplicationSceneBackgroundView shows either a live
// portal of the wallpaper or a stored poster snapshot, and PaperBoardUI tells failures to the unified log only. So 1.5 s after an app
// asks for a see-through style, the views under that background go to the boot log, one row each. Nothing is changed, only read.
#pragma once
#if TARGET_OS_IPHONE && !defined(NM_V2_HOST_TEST)
namespace nm_v2_wallpaper {

static IMP gSetStyle = nullptr, gSetStyleAnimated = nullptr;
static std::atomic<uint32_t> gAsked{0};

static void tellViews(id root) {    // main queue
    using IdFn = id (*)(id, SEL);
    using BoolFn = BOOL (*)(id, SEL);
    using DblFn = double (*)(id, SEL);
    using RectFn = CGRect (*)(id, SEL);
    using IntFn = NSInteger (*)(id, SEL);
    struct Node {id view; unsigned depth;};
    Node stack[32];
    unsigned used = 0, told = 0;
    stack[used++] = {root, 0};
    while (used && told < 10) {
        const Node n = stack[--used];
        const char *name = class_getName(object_getClass(n.view));
        const size_t len = strlen(name);
        const CGRect f = ((RectFn)objc_msgSend)(n.view, sel_registerName("frame"));
        id layer = ((IdFn)objc_msgSend)(n.view, sel_registerName("layer"));
        const bool contents = layer && ((IdFn)objc_msgSend)(layer, sel_registerName("contents"));
        char more[32] = "";
        const SEL style = sel_registerName("effectiveStyle"), valid = sel_registerName("isValid"), source = sel_registerName("source");
        size_t at = 0;
        auto add = [&](const char *key, long value) {
            if (at < sizeof(more)) {
                const int w = snprintf(more + at, sizeof(more) - at, " %s%ld", key, value);
                at = w < 0 ? sizeof(more) : at + (size_t)w;
            }
        };
        if ([n.view respondsToSelector:style]) add("s", (long)((IntFn)objc_msgSend)(n.view, style));
        if ([n.view respondsToSelector:valid]) add("v", (long)((BoolFn)objc_msgSend)(n.view, valid));
        if ([n.view respondsToSelector:source]) add("src", (long)(((IdFn)objc_msgSend)(n.view, source) != nil));
        char line[96];
        snprintf(line, sizeof(line), "bg%u.%u %s h%d a%d %dx%d c%d%s", told, n.depth, len > 30 ? name + len - 30 : name,
                 (int)((BoolFn)objc_msgSend)(n.view, sel_registerName("isHidden")),
                 (int)(((DblFn)objc_msgSend)(n.view, sel_registerName("alpha")) * 100.0), (int)f.size.width, (int)f.size.height,
                 (int)contents, more);
        nm_v2_kernel_note_refusal(line);
        ++told;
        id subs = ((IdFn)objc_msgSend)(n.view, sel_registerName("subviews"));
        const NSUInteger count = subs ? [(NSArray *)subs count] : 0;
        for (NSUInteger i = count; i > 0 && used < 32; --i) stack[used++] = {[(NSArray *)subs objectAtIndex:i - 1], n.depth + 1};
    }
}

static void asked(id view, NSInteger style) {
    if (style == 0 || style == 1) return;   // 1 is an opaque app
    if (gAsked.fetch_add(1, std::memory_order_relaxed) != 0) return;
    char line[64];
    snprintf(line, sizeof(line), "bg asked style %ld", (long)style);
    nm_v2_kernel_note_refusal(line);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1500 * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ tellViews(view); });
}

static void setStyle(id self, SEL cmd, NSInteger style) {
    ((void (*)(id, SEL, NSInteger))gSetStyle)(self, cmd, style);
    asked(self, style);
}
static void setStyleAnimated(id self, SEL cmd, NSInteger style, id settings) {
    ((void (*)(id, SEL, NSInteger, id))gSetStyleAnimated)(self, cmd, style, settings);
    asked(self, style);
}

static void deviceCreated(void) {
    const char *prog = getprogname();
    static std::atomic<bool> done{false};
    if (!prog || strcmp(prog, "SpringBoard") || !nm_v2_trace_steps() || done.exchange(true)) return;
    Class cls = objc_getClass("SBApplicationSceneBackgroundView");
    if (!cls) {
        nm_v2_kernel_note_refusal("bg no class");
        return;
    }
    if (Method m = class_getInstanceMethod(cls, sel_registerName("setWallpaperStyle:"))) {
        gSetStyle = method_getImplementation(m);
        method_setImplementation(m, (IMP)setStyle);
    }
    if (Method m = class_getInstanceMethod(cls, sel_registerName("setWallpaperStyle:withAnimationSettings:"))) {
        gSetStyleAnimated = method_getImplementation(m);
        method_setImplementation(m, (IMP)setStyleAnimated);
    }
    nm_v2_kernel_note_refusal(gSetStyle && gSetStyleAnimated ? "bg watching" : "bg setter missing");
    // Does RenderBox stay off the GPU here (keepRenderBoxOnCpu)? "queue made" from SpringBoard would be the other sign that it does not.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        Class rb = objc_getClass("RBDevice");
        nm_v2_kernel_note_refusal(!rb ? "rb none" : ((BOOL (*)(id, SEL))objc_msgSend)((id)rb, sel_registerName("isSupported")) ? "rb gpu" : "rb cpu");
    });
}

}  // namespace nm_v2_wallpaper
#endif
