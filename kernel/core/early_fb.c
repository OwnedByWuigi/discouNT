/* early_fb.c — Minimal early-boot framebuffer using GRUB's multiboot info.
 * This runs BEFORE the fb.sys driver is loaded and works by writing directly
 * to the linear framebuffer address that GRUB's VBE mode has set up.
 * Once fb.sys is loaded and DriverInstallFb resolves the real pointers, the
 * driver_stubs trampolines take over and this code is no longer used. */

#include <stdint.h>
#include "mm/mm.h"
#include "core/early_fb.h"
#include "arch/x86/multiboot.h"
#include "mm/mm.h"
#include "core/util.h"
#include "serial.h"
#include "io/port.h"
#include "io/pci.h"

static int efb_active = 0;
static uint8_t *efb_addr = 0;
static int efb_pitch = 0;
static int efb_width = 0;
static int efb_height = 0;
static int efb_bpp = 0;

static uint32_t *efb_surface = 0;

/* --- BGA Hardware fallback --- */
#define BGA_IOPORT_INDEX      0x01CE
#define BGA_IOPORT_DATA       0x01CF
#define BGA_INDEX_ID          0
#define BGA_INDEX_XRES        1
#define BGA_INDEX_YRES        2
#define BGA_INDEX_BPP         3
#define BGA_INDEX_ENABLE      4
#define BGA_INDEX_VIRT_WIDTH  6
#define BGA_INDEX_VIRT_HEIGHT 7
#define BGA_INDEX_X_OFFSET    8
#define BGA_INDEX_Y_OFFSET    9

#define BGA_DISABLED   0x00
#define BGA_ENABLED    0x01
#define BGA_LFB_ENABLED 0x40
#define BGA_NOCLEARMEM  0x80

static void bga_write(uint16_t index, uint16_t value) {
    outw(BGA_IOPORT_INDEX, index);
    outw(BGA_IOPORT_DATA, value);
}

static uint16_t bga_read(uint16_t index) {
    outw(BGA_IOPORT_INDEX, index);
    return inw(BGA_IOPORT_DATA);
}

static uint32_t bga_find_lfb(void) {
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint32_t id = PciConfigRead32((uint8_t)bus, slot, func, 0x00);
                if (id == 0xFFFFFFFFU) {
                    if (func == 0) break;
                    continue;
                }
                if ((id & 0xFFFFU) == 0x1234 && ((id >> 16) & 0xFFFFU) == 0x1111) {
                    uint32_t bar0 = PciConfigRead32((uint8_t)bus, slot, func, 0x10);
                    if ((bar0 & 0xFFFFFFF0U) != 0) return bar0 & 0xFFFFFFF0U;
                }
            }
        }
    }
    return 0xE0000000U;
}

static int try_force_bga(void) {
    uint16_t id = bga_read(BGA_INDEX_ID);
    uint32_t phys;
    if (id < 0xB0C0 || id > 0xB0C5) return 0;
    
    phys = bga_find_lfb();
    if (phys < 0x100000U) return 0;

    bga_write(BGA_INDEX_ENABLE, BGA_DISABLED);
    bga_write(BGA_INDEX_XRES, 1024);
    bga_write(BGA_INDEX_YRES, 768);
    bga_write(BGA_INDEX_VIRT_WIDTH, 1024);
    bga_write(BGA_INDEX_VIRT_HEIGHT, 768 * 2);
    bga_write(BGA_INDEX_BPP, 32);
    bga_write(BGA_INDEX_X_OFFSET, 0);
    bga_write(BGA_INDEX_Y_OFFSET, 0);
    bga_write(BGA_INDEX_ENABLE, BGA_ENABLED | BGA_LFB_ENABLED | BGA_NOCLEARMEM);

    if (bga_read(BGA_INDEX_XRES) != 1024 || bga_read(BGA_INDEX_YRES) != 768) return 0;

    efb_addr = (uint8_t*)(uintptr_t)phys;
    efb_width = 1024;
    efb_height = 768;
    efb_pitch = 1024 * 4;
    efb_bpp = 32;
    return 1;
}

int EarlyFbInit(void *mb_info_ptr) {
    MULTIBOOT_INFO *mbi = (MULTIBOOT_INFO*)mb_info_ptr;
    uint32_t pixels;
    int from_multiboot = 0;

    if (mbi && (mbi->flags & MULTIBOOT_INFO_FRAMEBUFFER) && mbi->framebuffer_type == 1 &&
        mbi->framebuffer_bpp >= 15 && mbi->framebuffer_bpp <= 32 &&
        mbi->framebuffer_addr <= 0xFFFFFFFFULL) {
        
        efb_addr   = (uint8_t*)(uintptr_t)mbi->framebuffer_addr;
        efb_pitch  = mbi->framebuffer_pitch;
        efb_width  = mbi->framebuffer_width;
        efb_height = mbi->framebuffer_height;
        efb_bpp    = mbi->framebuffer_bpp;
        from_multiboot = 1;
    }

    if (!from_multiboot && !try_force_bga()) {
        SerialPutString("[EARLY_FB] Neither multiboot FB nor BGA available\r\n");
        return 0;
    }

    pixels = efb_width * efb_height;
    efb_surface = (uint32_t*)kmalloc(pixels * sizeof(uint32_t));
    if (!efb_surface) {
        SerialPutString("[EARLY_FB] Surface alloc failed\r\n");
        return 0;
    }

    /* Clear surface to dark background */
    {
        uint32_t i;
        for (i = 0; i < pixels; i++)
            efb_surface[i] = 0x000B0F19;
    }

    efb_active = 1;

    SerialPutString("[EARLY_FB] Active: ");
    SerialPrintDec(efb_width);
    SerialPutString("x");
    SerialPrintDec(efb_height);
    SerialPutString("x");
    SerialPrintDec(efb_bpp);
    SerialPutString(" @ 0x");
    SerialPrintHex((uint32_t)(uintptr_t)efb_addr);
    SerialPutString("\r\n");

    return 1;
}

int EarlyFbIsActive(void) {
    return efb_active;
}

int EarlyFbGetWidth(void) { return efb_width; }
int EarlyFbGetHeight(void) { return efb_height; }

void EarlyFbPutPixel(int x, int y, uint32_t rgb) {
    if (!efb_active || x < 0 || y < 0 || x >= efb_width || y >= efb_height)
        return;
    efb_surface[y * efb_width + x] = rgb;
}

void EarlyFbFillRect(int x, int y, int w, int h, uint32_t rgb) {
    int ix, iy;
    if (!efb_active) return;
    /* Clip */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > efb_width) w = efb_width - x;
    if (y + h > efb_height) h = efb_height - y;
    if (w <= 0 || h <= 0) return;

    for (iy = y; iy < y + h; iy++)
        for (ix = x; ix < x + w; ix++)
            efb_surface[iy * efb_width + ix] = rgb;
}

void EarlyFbSwapBuffers(void) {
    int y;
    if (!efb_active || !efb_surface) return;

    if (efb_bpp == 32) {
        /* Direct 32-bit blit */
        for (y = 0; y < efb_height; y++) {
            uint32_t *dst = (uint32_t*)(efb_addr + y * efb_pitch);
            uint32_t *src = efb_surface + y * efb_width;
            int x;
            for (x = 0; x < efb_width; x++)
                dst[x] = src[x] & 0x00FFFFFF;
        }
    } else if (efb_bpp == 24) {
        for (y = 0; y < efb_height; y++) {
            uint8_t *dst = efb_addr + y * efb_pitch;
            uint32_t *src = efb_surface + y * efb_width;
            int x;
            for (x = 0; x < efb_width; x++) {
                uint32_t c = src[x];
                dst[x * 3 + 0] = c & 0xFF;
                dst[x * 3 + 1] = (c >> 8) & 0xFF;
                dst[x * 3 + 2] = (c >> 16) & 0xFF;
            }
        }
    }
}

/* Minimal 5x7 font for debug text overlay */
static const uint8_t efb_font[][7] = {
    {0,0,0,0,0,0,0},      /* space */
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
    {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2},
    {31,16,30,1,1,17,14}, {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14}, {14,17,17,15,1,2,12},
    /* A-Z */
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
    {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14}, {7,2,2,2,2,18,12},
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
};

static const uint8_t *efb_glyph(char c) {
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c == ' ') return efb_font[0];
    if (c >= '0' && c <= '9') return efb_font[1 + c - '0'];
    if (c >= 'A' && c <= 'Z') return efb_font[11 + c - 'A'];
    /* Special characters */
    if (c == '>' || c == ':' || c == '[' || c == ']' || c == '.' ||
        c == '(' || c == ')' || c == '-' || c == '_' || c == '/' ||
        c == ',' || c == '!' || c == '?')
        return efb_font[0]; /* render as space for now */
    return efb_font[0];
}

void EarlyFbDrawImageCentered(const uint32_t *pixels, int img_w, int img_h) {
    int ox, oy, x, y;
    if (!efb_active || !pixels) return;

    ox = (efb_width  - img_w) / 2;
    oy = (efb_height - img_h) / 2;

    for (y = 0; y < img_h; y++) {
        int dy = oy + y;
        if (dy < 0 || dy >= efb_height) continue;
        for (x = 0; x < img_w; x++) {
            int dx = ox + x;
            uint32_t p, a, r, g, b;
            if (dx < 0 || dx >= efb_width) continue;

            p = pixels[y * img_w + x];
            a = (p >> 24) & 0xFF;
            if (a == 0) continue;

            r = (p >> 16) & 0xFF;
            g = (p >>  8) & 0xFF;
            b =  p        & 0xFF;

            if (a < 255) {
                uint32_t bg = efb_surface[dy * efb_width + dx];
                uint32_t br = (bg >> 16) & 0xFF;
                uint32_t bg_ = (bg >> 8) & 0xFF;
                uint32_t bb  =  bg       & 0xFF;
                r = (r * a + br  * (255 - a)) >> 8;
                g = (g * a + bg_ * (255 - a)) >> 8;
                b = (b * a + bb  * (255 - a)) >> 8;
            }

            efb_surface[dy * efb_width + dx] = (r << 16) | (g << 8) | b;
        }
    }
}

void EarlyFbDrawStringTransparent(int x, int y, const char *str, uint32_t color) {
    if (!efb_active || !str) return;
    while (*str) {
        const uint8_t *g = efb_glyph(*str);
        int gy, gx;
        for (gy = 0; gy < 7; gy++) {
            for (gx = 0; gx < 5; gx++) {
                if (g[gy] & (1 << (4 - gx))) {
                    int px = x + gx;
                    int py = y + gy;
                    if (px >= 0 && px < efb_width && py >= 0 && py < efb_height)
                        efb_surface[py * efb_width + px] = color;
                }
            }
        }
        x += 6;
        str++;
    }
}

void EarlyFbShutdown(void) {
    if (efb_surface) {
        kfree(efb_surface);
        efb_surface = 0;
    }
    efb_active = 0;
}
