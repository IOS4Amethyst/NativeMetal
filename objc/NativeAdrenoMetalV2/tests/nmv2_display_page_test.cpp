// Host test of NMV2DisplayPage.h: only the display's own pages skip the wait for the GPU.
#include "../NMV2DisplayPage.h"
#include <stdio.h>

int main() {
    const char *pages[] = {"CA Framebuffer", "CA Framebuffer (Default)"};
    const char *others[] = {nullptr, "", "CA Snapshot (Protected)", "CA Snapshot (Unprotected)", "CA Clone Surface",
                            "CA Server Flipbook Framebuffer", "CA Assembly Buffer", "CA Framebuffer 2", "ca framebuffer", "CA Frame"};
    for (const char *n : pages) if (!nm_v2_display_page_name(n)) { fprintf(stderr, "FAIL page %s\n", n); return 1; }
    for (const char *n : others) if (nm_v2_display_page_name(n)) { fprintf(stderr, "FAIL other %s\n", n ? n : "(none)"); return 1; }
    puts("display page names ok");
}
