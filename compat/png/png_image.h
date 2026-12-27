#ifndef DISCOUNT_PNG_IMAGE_H
#define DISCOUNT_PNG_IMAGE_H

#include <stdint.h>

typedef struct {
    int width, height;
    uint32_t *pixels;  /* 0xAARRGGBB format — alpha channel preserved */
} PNG_IMAGE;

int PngDecodeImage(const void *data, uint32_t size, PNG_IMAGE *image);
void PngFreeImage(PNG_IMAGE *image);

#endif
