#include <stdint.h>
#include <stddef.h>
#include "mm/mm.h"
#include "png_image.h"

/* Extern declarations for project's utility functions */
extern void *memcpy(void *dest, const void *src, unsigned long n);
extern void *memset(void *s, int c, unsigned long n);

/* --- UTILS --- */

static uint32_t get32be(const uint8_t *p) {
    return (p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

/* --- INFLATE --- */

#define MAX_BITS 16
#define MAX_CODE_LITERALS 288
#define MAX_CODE_DISTANCES 32
#define MAX_CODE_LENGTHS 19

typedef struct {
    uint16_t counts[MAX_BITS + 1];
    uint16_t symbols[MAX_CODE_LITERALS];
    int max_bit_len;
} huffman_t;

typedef struct {
    const uint8_t *in;
    uint32_t in_len;
    uint32_t in_pos;
    uint32_t bit_buf;
    int bit_cnt;

    uint8_t *out;
    uint32_t out_len;
    uint32_t out_pos;

    int error;
} state_t;

static int get_bits(state_t *s, int n) {
    while (s->bit_cnt < n) {
        if (s->in_pos >= s->in_len) {
            s->error = 1;
            return 0;
        }
        s->bit_buf |= (s->in[s->in_pos++] << s->bit_cnt);
        s->bit_cnt += 8;
    }
    int res = s->bit_buf & ((1 << n) - 1);
    s->bit_buf >>= n;
    s->bit_cnt -= n;
    return res;
}

static int build_huffman(huffman_t *h, const uint8_t *lengths, int num) {
    int i, j;
    for (i = 0; i <= MAX_BITS; i++) h->counts[i] = 0;
    for (i = 0; i < num; i++) {
        if (lengths[i] > MAX_BITS) return 0;
        h->counts[lengths[i]]++;
    }
    h->counts[0] = 0;
    
    uint16_t offsets[MAX_BITS + 1];
    offsets[1] = 0;
    for (i = 1; i < MAX_BITS; i++) {
        offsets[i + 1] = offsets[i] + h->counts[i];
    }
    for (i = 0; i < num; i++) {
        if (lengths[i] != 0) {
            h->symbols[offsets[lengths[i]]++] = i;
        }
    }
    h->max_bit_len = 0;
    for (i = MAX_BITS; i >= 1; i--) {
        if (h->counts[i] > 0) {
            h->max_bit_len = i;
            break;
        }
    }
    return 1;
}

static int decode_symbol(state_t *s, const huffman_t *h) {
    int bit_len = 1;
    int code = 0;
    int first = 0;
    int index = 0;

    while (bit_len <= h->max_bit_len) {
        code |= get_bits(s, 1);
        int count = h->counts[bit_len];
        if (code - first < count) {
            return h->symbols[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        bit_len++;
    }
    s->error = 1;
    return 0;
}

static void inflate_uncompressed(state_t *s) {
    s->bit_buf = 0;
    s->bit_cnt = 0;
    if (s->in_pos + 4 > s->in_len) { s->error = 1; return; }
    uint16_t len = s->in[s->in_pos] | (s->in[s->in_pos+1] << 8);
    uint16_t nlen = s->in[s->in_pos+2] | (s->in[s->in_pos+3] << 8);
    s->in_pos += 4;
    if (len != (uint16_t)~nlen) { s->error = 1; return; }
    if (s->in_pos + len > s->in_len || s->out_pos + len > s->out_len) { s->error = 1; return; }
    for (int i = 0; i < len; i++) {
        s->out[s->out_pos++] = s->in[s->in_pos++];
    }
}

static const uint16_t length_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t length_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const uint8_t dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static void inflate_huffman(state_t *s, const huffman_t *lit_h, const huffman_t *dist_h) {
    while (!s->error) {
        int sym = decode_symbol(s, lit_h);
        if (s->error) return;
        if (sym < 256) {
            if (s->out_pos >= s->out_len) { s->error = 1; return; }
            s->out[s->out_pos++] = sym;
        } else if (sym == 256) {
            break;
        } else {
            sym -= 257;
            if (sym >= 29) { s->error = 1; return; }
            int len = length_base[sym] + get_bits(s, length_extra[sym]);
            
            int dist_sym = decode_symbol(s, dist_h);
            if (s->error || dist_sym >= 30) { s->error = 1; return; }
            int dist = dist_base[dist_sym] + get_bits(s, dist_extra[dist_sym]);
            
            if (s->out_pos + len > s->out_len) { s->error = 1; return; }
            for (int i = 0; i < len; i++) {
                if (s->out_pos < dist) { s->error = 1; return; }
                s->out[s->out_pos] = s->out[s->out_pos - dist];
                s->out_pos++;
            }
        }
    }
}

static void inflate_fixed(state_t *s) {
    uint8_t lit_lens[288];
    uint8_t dist_lens[32];
    for (int i = 0; i < 144; i++) lit_lens[i] = 8;
    for (int i = 144; i < 256; i++) lit_lens[i] = 9;
    for (int i = 256; i < 280; i++) lit_lens[i] = 7;
    for (int i = 280; i < 288; i++) lit_lens[i] = 8;
    for (int i = 0; i < 32; i++) dist_lens[i] = 5;

    huffman_t lit_h, dist_h;
    if (!build_huffman(&lit_h, lit_lens, 288) || !build_huffman(&dist_h, dist_lens, 32)) {
        s->error = 1;
        return;
    }
    inflate_huffman(s, &lit_h, &dist_h);
}

static void inflate_dynamic(state_t *s) {
    int hlit = get_bits(s, 5) + 257;
    int hdist = get_bits(s, 5) + 1;
    int hclen = get_bits(s, 4) + 4;
    
    uint8_t clen[19] = {0};
    static const uint8_t clen_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    for (int i = 0; i < hclen; i++) {
        clen[clen_order[i]] = get_bits(s, 3);
    }
    
    huffman_t clen_h;
    if (!build_huffman(&clen_h, clen, 19)) { s->error = 1; return; }
    
    uint8_t lens[MAX_CODE_LITERALS + MAX_CODE_DISTANCES];
    int num_lens = hlit + hdist;
    int idx = 0;
    while (idx < num_lens) {
        int sym = decode_symbol(s, &clen_h);
        if (s->error) return;
        if (sym < 16) {
            lens[idx++] = sym;
        } else if (sym == 16) {
            if (idx == 0) { s->error = 1; return; }
            int rep = 3 + get_bits(s, 2);
            while (rep--) lens[idx++] = lens[idx - 1];
        } else if (sym == 17) {
            int rep = 3 + get_bits(s, 3);
            while (rep--) lens[idx++] = 0;
        } else if (sym == 18) {
            int rep = 11 + get_bits(s, 7);
            while (rep--) lens[idx++] = 0;
        }
    }
    
    huffman_t lit_h, dist_h;
    if (!build_huffman(&lit_h, lens, hlit) || !build_huffman(&dist_h, lens + hlit, hdist)) {
        s->error = 1;
        return;
    }
    inflate_huffman(s, &lit_h, &dist_h);
}

static int zlib_decompress(const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t out_len) {
    if (in_len < 6) return 0; /* 2 byte header + 4 byte adler32 */
    /* Check zlib header */
    if ((in[0] & 0x0F) != 8) return 0;
    if (((in[0] * 256 + in[1]) % 31) != 0) return 0;

    state_t s;
    s.in = in + 2; /* Skip zlib header */
    s.in_len = in_len - 6; /* Skip adler32 */
    s.in_pos = 0;
    s.bit_buf = 0;
    s.bit_cnt = 0;
    s.out = out;
    s.out_len = out_len;
    s.out_pos = 0;
    s.error = 0;

    int bfinal = 0;
    while (!bfinal && !s.error) {
        bfinal = get_bits(&s, 1);
        int btype = get_bits(&s, 2);
        if (btype == 0) {
            inflate_uncompressed(&s);
        } else if (btype == 1) {
            inflate_fixed(&s);
        } else if (btype == 2) {
            inflate_dynamic(&s);
        } else {
            s.error = 1;
        }
    }
    return !s.error && s.out_pos == out_len;
}

/* --- PNG PARSER --- */

static inline int paeth_predictor(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

int PngDecodeImage(const void *data, uint32_t size, PNG_IMAGE *image) {
    if (!data || !image || size < 33) return 0;
    const uint8_t *p = data;
    
    /* PNG Signature */
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    for (int i = 0; i < 8; i++) {
        if (p[i] != sig[i]) return 0;
    }
    
    p += 8;
    
    uint32_t width = 0, height = 0;
    uint8_t bit_depth = 0, color_type = 0, comp = 0, filter = 0, interlace = 0;
    
    /* IDAT collection */
    uint8_t *idat_buf = NULL;
    uint32_t idat_size = 0;
    uint32_t idat_cap = 0;
    
    int ok = 0;
    while (p + 8 <= (const uint8_t *)data + size) {
        uint32_t len = get32be(p);
        uint32_t type = get32be(p + 4);
        p += 8;
        if (p + len + 4 > (const uint8_t *)data + size) goto cleanup; /* 4 byte CRC */
        
        if (type == 0x49484452) { /* IHDR */
            if (len != 13) goto cleanup;
            width = get32be(p);
            height = get32be(p + 4);
            bit_depth = p[8];
            color_type = p[9];
            comp = p[10];
            filter = p[11];
            interlace = p[12];
            
            if (width == 0 || height == 0 || bit_depth != 8 || comp != 0 || filter != 0 || interlace != 0) {
                goto cleanup;
            }
            if (color_type != 0 && color_type != 2 && color_type != 4 && color_type != 6) {
                goto cleanup;
            }
        } else if (type == 0x49444154) { /* IDAT */
            if (!idat_buf) {
                idat_cap = len > 4096 ? len * 2 : 8192;
                idat_buf = kmalloc(idat_cap);
                if (!idat_buf) goto cleanup;
            } else if (idat_size + len > idat_cap) {
                uint32_t new_cap = idat_cap * 2 + len;
                uint8_t *new_buf = kmalloc(new_cap);
                if (!new_buf) goto cleanup;
                memcpy(new_buf, idat_buf, idat_size);
                kfree(idat_buf);
                idat_buf = new_buf;
                idat_cap = new_cap;
            }
            memcpy(idat_buf + idat_size, p, len);
            idat_size += len;
        } else if (type == 0x49454E44) { /* IEND */
            break;
        }
        
        p += len + 4; /* skip data + crc */
    }
    
    if (!idat_buf || !width || !height) goto cleanup;
    
    int bpp = 0;
    if (color_type == 0) bpp = 1;
    else if (color_type == 2) bpp = 3;
    else if (color_type == 4) bpp = 2;
    else if (color_type == 6) bpp = 4;
    
    uint32_t row_bytes = width * bpp;
    uint32_t uncomp_size = height * (row_bytes + 1); /* +1 for filter byte */
    
    uint8_t *uncomp_buf = kmalloc(uncomp_size);
    if (!uncomp_buf) goto cleanup;
    
    if (!zlib_decompress(idat_buf, idat_size, uncomp_buf, uncomp_size)) {
        kfree(uncomp_buf);
        goto cleanup;
    }
    
    image->width = width;
    image->height = height;
    image->pixels = kmalloc(width * height * sizeof(uint32_t));
    if (!image->pixels) {
        kfree(uncomp_buf);
        goto cleanup;
    }
    
    uint8_t *prev_row = NULL;
    for (uint32_t y = 0; y < height; y++) {
        uint8_t *row = uncomp_buf + y * (row_bytes + 1);
        uint8_t filter_type = row[0];
        uint8_t *pixel_data = row + 1;
        
        for (uint32_t x = 0; x < row_bytes; x++) {
            uint8_t left = x >= (uint32_t)bpp ? pixel_data[x - bpp] : 0;
            uint8_t up = prev_row ? prev_row[x] : 0;
            uint8_t up_left = (prev_row && x >= (uint32_t)bpp) ? prev_row[x - bpp] : 0;
            
            if (filter_type == 1) {
                pixel_data[x] += left;
            } else if (filter_type == 2) {
                pixel_data[x] += up;
            } else if (filter_type == 3) {
                pixel_data[x] += (left + up) / 2;
            } else if (filter_type == 4) {
                pixel_data[x] += paeth_predictor(left, up, up_left);
            }
        }
        
        for (uint32_t x = 0; x < width; x++) {
            uint8_t *src = pixel_data + x * bpp;
            uint32_t a = 0xFF, r = 0, g = 0, b = 0;
            if (color_type == 0) {
                r = g = b = src[0];
            } else if (color_type == 2) {
                r = src[0]; g = src[1]; b = src[2];
            } else if (color_type == 4) {
                r = g = b = src[0]; a = src[1];
            } else if (color_type == 6) {
                r = src[0]; g = src[1]; b = src[2]; a = src[3];
            }
            image->pixels[y * width + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
        prev_row = pixel_data;
    }
    
    kfree(uncomp_buf);
    ok = 1;

cleanup:
    if (idat_buf) kfree(idat_buf);
    if (!ok && image && image->pixels) {
        kfree(image->pixels);
        image->pixels = NULL;
    }
    return ok;
}

void PngFreeImage(PNG_IMAGE *image) {
    if (image && image->pixels) {
        kfree(image->pixels);
        image->pixels = NULL;
    }
    if (image) {
        image->width = 0;
        image->height = 0;
    }
}
