#ifndef EARLY_FB_H
#define EARLY_FB_H

#include <stdint.h>

/* Early-boot framebuffer that works before fb.sys driver is loaded.
 * Uses the multiboot framebuffer set up by GRUB directly. */
int  EarlyFbInit(void *mb_info_ptr);
int  EarlyFbIsActive(void);
int  EarlyFbGetWidth(void);
int  EarlyFbGetHeight(void);
void EarlyFbPutPixel(int x, int y, uint32_t rgb);
void EarlyFbFillRect(int x, int y, int w, int h, uint32_t rgb);
void EarlyFbDrawImageCentered(const uint32_t *pixels, int img_w, int img_h);
void EarlyFbSwapBuffers(void);
void EarlyFbDrawStringTransparent(int x, int y, const char *str, uint32_t color);
void EarlyFbShutdown(void);

#endif
