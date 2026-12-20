// Amethyst (Redmi Note 14 Pro+, 1220x2712 @3x) runs the D94 identity. SpringBoard takes the sensor/island rectangle that every
// status bar centres on from a table compiled into SpringBoard per screen type
// (+[UISDisplaySingleRectShape(SpringBoard) sb_displayShapeForScreenType:]); no ADT or MobileGestalt value reaches it, so the
// D94 island (bottom edge 144 px) puts the status bar below the panel's hole punch. SpringBoard loads this driver (it is a Metal
// client), so when the bundle loads inside SpringBoard the method is replaced with one that returns the hole-punch rectangle from
// the panel's Android overlay (config_mainBuiltInDisplayCutout "M 0,0 H -33 V 104 H 33 V 0 H 0 Z": centred, 66 px wide, 0..104 px).
// Nothing on disk changes. NM_V2_SB_SHAPE=0 in SpringBoard's environment turns it off.
#pragma once
#if TARGET_OS_IPHONE && !defined(NM_V2_HOST_TEST)
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#include <objc/runtime.h>
#include <stdlib.h>
#include <string.h>

@protocol NMV2RectShape
- (instancetype)initWithRect:(CGRect)rect;
@end

namespace nm_v2_sbshape {

// Panel geometry in pixels (native orientation) and its scale.
constexpr double kPanelWidthPx = 1220.0, kHoleWidthPx = 66.0, kHoleBottomPx = 104.0, kScale = 3.0;

static IMP gOriginal = nullptr;

static id shapeForScreenType(id self, SEL cmd, long long screenType) {
    id original = gOriginal ? ((id (*)(id, SEL, long long))gOriginal)(self, cmd, screenType) : nil;
    // Only the screen types that have an island get a shape; keep "none" as none.
    if (!original) return original;
    Class shapeClass = NSClassFromString(@"UISDisplaySingleRectShape");
    if (!shapeClass) return original;
    const CGRect hole = CGRectMake((kPanelWidthPx - kHoleWidthPx) / 2.0 / kScale, 0.0, kHoleWidthPx / kScale, kHoleBottomPx / kScale);
    id<NMV2RectShape> shape = [(id<NMV2RectShape>)[shapeClass alloc] initWithRect:hole];
    return shape ? (id)shape : original;
}

__attribute__((constructor)) static void install(void) {
    const char *prog = getprogname();
    if (!prog || strcmp(prog, "SpringBoard") != 0) return;
    const char *env = getenv("NM_V2_SB_SHAPE");
    if (env && env[0] == '0') return;
    Class shapeClass = objc_getClass("UISDisplaySingleRectShape");
    if (!shapeClass) return;
    Method m = class_getClassMethod(shapeClass, sel_registerName("sb_displayShapeForScreenType:"));
    if (!m) return;
    gOriginal = method_setImplementation(m, (IMP)shapeForScreenType);
}

}  // namespace nm_v2_sbshape
#endif
