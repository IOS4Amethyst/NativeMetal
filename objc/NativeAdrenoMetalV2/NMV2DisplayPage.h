// Which IOSurfaces of the render server are the pages it shows on the display, by the name QuartzCore gives them.
//
// The driver waits for the GPU after every write of the render server into a linear IOSurface, because a screen capture is handed to
// another process right after the commit. On amethyst the display pages are linear too, so the display thread waited for the GPU in every
// frame, and 1080p60 video lost a quarter of its frames (kaud63: 60.1 decoded, 46.3 shown per second, GPU 43 % busy).
// The display does not need that wait: the kernel takes the newest submitted GPU fence when the page is swapped in and flips only when
// it has passed (GopFramebuffer gpuWrote), and its GPU copy runs behind the rendering on the same ring.
//
// iOS 27.0.1 names (QuartzCore current_page_surface and finish_update): "CA Framebuffer" and "CA Framebuffer (Default)". Captures and
// copies have other names ("CA Snapshot (Protected)", "CA Clone Surface", "CA Server Flipbook Framebuffer", or an app's own) and still wait.
#pragma once
#include <string.h>

static inline bool nm_v2_display_page_name(const char *name) {
    return name && (strcmp(name, "CA Framebuffer") == 0 || strcmp(name, "CA Framebuffer (Default)") == 0);
}
