#include <stdint.h>
#include "core/boot_anim.h"
#include "core/early_fb.h"
#include "core/util.h"
#include "mm/mm.h"
#include "cdfs.h"
#include "serial.h"
#include "png_image.h"

#define BOOT_ANIM_FRAME_COUNT 3

static const char *const boot_anim_paths[BOOT_ANIM_FRAME_COUNT] = {
    "/DISCOUNT/BOOT/IMAGES/boot-1_1.png",
    "/DISCOUNT/BOOT/IMAGES/boot-2_1.png",
    "/DISCOUNT/BOOT/IMAGES/boot-3_1.png"
};

static PNG_IMAGE boot_anim_images[BOOT_ANIM_FRAME_COUNT];
static uint8_t boot_anim_loaded[BOOT_ANIM_FRAME_COUNT];
static int boot_anim_debug;
static int boot_anim_active;
static int boot_anim_overlay_y;

static void boot_anim_draw_fallback(void) {
    if (!EarlyFbIsActive()) return;
    EarlyFbFillRect(0, 0, EarlyFbGetWidth(), EarlyFbGetHeight(), 0x000B0F19);
    EarlyFbDrawStringTransparent(24, 24, "discouNT", 0x00FFFFFF);
    EarlyFbSwapBuffers();
}

static int boot_anim_load_frame(uint32_t index) {
    uint8_t *buffer = 0;
    uint32_t size = 0;
    PNG_IMAGE image;
    memset(&image, 0, sizeof(image));
    if (index >= BOOT_ANIM_FRAME_COUNT) return 0;
    if (boot_anim_loaded[index]) return 1;
    if (!CdfsReadFile(boot_anim_paths[index], &buffer, &size)) return 0;
    if (!PngDecodeImage(buffer, size, &image)) {
        kfree(buffer);
        return 0;
    }
    kfree(buffer);
    boot_anim_images[index] = image;
    boot_anim_loaded[index] = 1;
    return 1;
}

static void boot_anim_show_frame(uint32_t index) {
    if (!boot_anim_active || !EarlyFbIsActive()) return;
    if (index >= BOOT_ANIM_FRAME_COUNT) index = BOOT_ANIM_FRAME_COUNT - 1;
    if (boot_anim_load_frame(index)) {
        PNG_IMAGE *image = &boot_anim_images[index];
        EarlyFbFillRect(0, 0, EarlyFbGetWidth(), EarlyFbGetHeight(), 0x000B0F19);
        EarlyFbDrawImageCentered(image->pixels, image->width, image->height);
        EarlyFbSwapBuffers();
    } else if (index == 0) {
        boot_anim_draw_fallback();
    }
}

static void boot_anim_overlay(const char *line) {
    if (!boot_anim_active || !EarlyFbIsActive() || !line) return;
    if (boot_anim_debug) {
        EarlyFbDrawStringTransparent(8, boot_anim_overlay_y, line, 0x00E0E0E0);
        boot_anim_overlay_y += 10;
    } else {
        EarlyFbDrawStringTransparent(8, EarlyFbGetHeight() - 20, line, 0x00E0E0E0);
    }
    EarlyFbSwapBuffers();
}

void BootAnimSetDebugMode(int enabled) {
    boot_anim_debug = enabled != 0;
}

void BootAnimInit(void *mb_info_ptr) {
    (void)mb_info_ptr;
    boot_anim_overlay_y = 8;
    boot_anim_active = EarlyFbIsActive();
    if (!boot_anim_active) return;
    SerialSetScreenOverlay(boot_anim_overlay);
    boot_anim_show_frame(0);
}

void BootAnimStep(BOOT_ANIM_STATE state) {
    uint32_t frame = 0;
    if (!boot_anim_active) return;
    if (state == BOOT_ANIM_STATE_LOADING) frame = 1;
    else if (state == BOOT_ANIM_STATE_CLOSING) frame = 2;
    boot_anim_show_frame(frame);
}

void BootAnimWaitCompletion(void) {
    boot_anim_show_frame(BOOT_ANIM_FRAME_COUNT - 1);
    for (uint32_t i = 0; i < BOOT_ANIM_FRAME_COUNT; ++i) {
        if (boot_anim_loaded[i]) {
            PngFreeImage(&boot_anim_images[i]);
            boot_anim_loaded[i] = 0;
        }
    }
    boot_anim_active = 0;
}
