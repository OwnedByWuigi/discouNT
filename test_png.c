#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include "compat/png/png_image.h"

void *kmalloc(unsigned long size) { return malloc(size); }
void kfree(void *p) { free(p); }
void SerialPutString(const char *s) { printf("%s", s); }
void SerialPrintHex(unsigned int n) { printf("%x", n); }
void SerialPrintDec(unsigned int n) { printf("%d", n); }

int main() {
    FILE *f = fopen("media/boot_images/boot-1_1.png", "rb");
    if (!f) return 1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(size);
    fread(data, 1, size, f);
    fclose(f);

    PNG_IMAGE img;
    if (!PngDecodeImage(data, size, &img)) {
        printf("Decode failed\n");
        return 1;
    }
    printf("Decoded: %dx%d\n", img.width, img.height);
    int nz = 0;
    int solid = 0;
    for (int i = 0; i < img.width * img.height; i++) {
        uint32_t p = img.pixels[i];
        if (p != 0) nz++;
        if ((p >> 24) == 255) solid++;
    }
    printf("Non-zero pixels: %d\n", nz);
    printf("Solid pixels (alpha=255): %d\n", solid);
    return 0;
}
