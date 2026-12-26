/*
 * image_native.c — macOS (dylib) reimplementation of LenoImage's native layer.
 * Implements the image_native clib used by LenoImage/lib/image_native.leno.
 * Pixel layout is BGRA8888 (4 bytes per pixel), matching Image.px.
 */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define EXPORT __attribute__((visibility("default")))

typedef unsigned char u8;

static void swap_rb(u8* p, int n) {
    for (int i = 0; i < n; i++) {
        u8 t = p[i * 4]; p[i * 4] = p[i * 4 + 2]; p[i * 4 + 2] = t;
    }
}

EXPORT int im_version(void) { return 1; }

/* ---------------- decode / encode ---------------- */
EXPORT void* im_decode(const void* data, int n, void* out_w, void* out_h) {
    int w = 0, h = 0, comp = 0;
    if (n <= 0 || !data) return NULL;
    unsigned char* rgba = stbi_load_from_memory((const unsigned char*)data, n, &w, &h, &comp, 4);
    if (!rgba) return NULL;
    int cnt = w * h;
    swap_rb(rgba, cnt);
    *(int*)out_w = w;
    *(int*)out_h = h;
    return rgba; /* malloc'd by stb, free with free()/im_free */
}

EXPORT void im_free(void* p) { free(p); }

EXPORT void* im_encode_png(const void* bgra, int w, int h, void* out_n) {
    if (w <= 0 || h <= 0) return NULL;
    size_t cnt = (size_t)w * (size_t)h;
    unsigned char* rgba = (unsigned char*)malloc(cnt * 4);
    if (!rgba) return NULL;
    memcpy(rgba, bgra, cnt * 4);
    swap_rb(rgba, (int)cnt);
    int len = 0;
    unsigned char* png = stbi_write_png_to_mem(rgba, 0, w, h, 4, &len);
    free(rgba);
    if (!png) return NULL;
    *(int*)out_n = len;
    return png; /* stbrp / malloc'd, free with free() */
}

typedef struct { unsigned char* buf; int len; int cap; } MemBuf;
static void mb_write(void* ctx, void* data, int size) {
    MemBuf* m = (MemBuf*)ctx;
    if (m->len + size > m->cap) {
        int nc = m->cap ? m->cap * 2 : 4096;
        while (nc < m->len + size) nc *= 2;
        unsigned char* nb = (unsigned char*)realloc(m->buf, (size_t)nc);
        if (!nb) return;
        m->buf = nb; m->cap = nc;
    }
    memcpy(m->buf + m->len, data, (size_t)size);
    m->len += size;
}

EXPORT void* im_encode_jpeg(const void* bgra, int w, int h, int quality, void* out_n) {
    if (w <= 0 || h <= 0) return NULL;
    size_t cnt = (size_t)w * (size_t)h;
    unsigned char* rgba = (unsigned char*)malloc(cnt * 4);
    if (!rgba) return NULL;
    memcpy(rgba, bgra, cnt * 4);
    swap_rb(rgba, (int)cnt);
    if (quality < 1) quality = 1; if (quality > 100) quality = 100;
    MemBuf mb = {0};
    int ok = stbi_write_jpg_to_func(mb_write, &mb, w, h, 4, rgba, quality);
    free(rgba);
    if (!ok) { free(mb.buf); return NULL; }
    *(int*)out_n = mb.len;
    return mb.buf;
}

EXPORT void* im_encode_bmp(const void* bgra, int w, int h, void* out_n) {
    if (w <= 0 || h <= 0) return NULL;
    size_t cnt = (size_t)w * (size_t)h;
    unsigned char* rgba = (unsigned char*)malloc(cnt * 4);
    if (!rgba) return NULL;
    memcpy(rgba, bgra, cnt * 4);
    swap_rb(rgba, (int)cnt);
    MemBuf mb = {0};
    int ok = stbi_write_bmp_to_func(mb_write, &mb, w, h, 4, rgba);
    free(rgba);
    if (!ok) { free(mb.buf); return NULL; }
    *(int*)out_n = mb.len;
    return mb.buf;
}

/* ---------------- geometry ---------------- */
EXPORT void im_resize_box(const void* src, int sw, int sh, void* dst, int dw, int dh) {
    const u8* s = (const u8*)src;
    u8* d = (u8*)dst;
    for (int dy = 0; dy < dh; dy++) {
        double y0 = (double)dy * sh / dh, y1 = (double)(dy + 1) * sh / dh;
        int iy0 = (int)floor(y0), iy1 = (int)ceil(y1);
        if (iy1 > sh) iy1 = sh;
        for (int dx = 0; dx < dw; dx++) {
            double x0 = (double)dx * sw / dw, x1 = (double)(dx + 1) * sw / dw;
            int ix0 = (int)floor(x0), ix1 = (int)ceil(x1);
            if (ix1 > sw) ix1 = sw;
            double r = 0, g = 0, b = 0, a = 0, wsum = 0;
            for (int sy = iy0; sy < iy1; sy++) {
                double wy = fmin(y1, (double)sy + 1) - fmax(y0, (double)sy);
                if (wy <= 0) continue;
                for (int sx = ix0; sx < ix1; sx++) {
                    double wx = fmin(x1, (double)sx + 1) - fmax(x0, (double)sx);
                    if (wx <= 0) continue;
                    double wgt = wx * wy;
                    const u8* p = s + ((size_t)sy * sw + sx) * 4;
                    b += p[0] * wgt; g += p[1] * wgt; r += p[2] * wgt; a += p[3] * wgt;
                    wsum += wgt;
                }
            }
            u8* o = d + ((size_t)dy * dw + dx) * 4;
            if (wsum <= 0) { o[0] = o[1] = o[2] = o[3] = 0; continue; }
            o[0] = (u8)(b / wsum + 0.5); o[1] = (u8)(g / wsum + 0.5);
            o[2] = (u8)(r / wsum + 0.5); o[3] = (u8)(a / wsum + 0.5);
        }
    }
}

EXPORT void im_resize(const void* src, int sw, int sh, void* dst, int dw, int dh, int bilinear) {
    const u8* s = (const u8*)src;
    u8* d = (u8*)dst;
    if (!bilinear) {
        for (int dy = 0; dy < dh; dy++) {
            int sy = (int)((long long)dy * sh / dh);
            if (sy >= sh) sy = sh - 1;
            for (int dx = 0; dx < dw; dx++) {
                int sx = (int)((long long)dx * sw / dw);
                if (sx >= sw) sx = sw - 1;
                memcpy(d + ((size_t)dy * dw + dx) * 4, s + ((size_t)sy * sw + sx) * 4, 4);
            }
        }
        return;
    }
    for (int dy = 0; dy < dh; dy++) {
        double fy = ((double)dy + 0.5) * sh / dh - 0.5;
        int y0 = (int)floor(fy); double ty = fy - y0;
        int y1 = y0 + 1;
        if (y0 < 0) { y0 = 0; ty = 0; }
        if (y1 >= sh) y1 = sh - 1;
        if (y0 >= sh) y0 = sh - 1;
        for (int dx = 0; dx < dw; dx++) {
            double fx = ((double)dx + 0.5) * sw / dw - 0.5;
            int x0 = (int)floor(fx); double tx = fx - x0;
            int x1 = x0 + 1;
            if (x0 < 0) { x0 = 0; tx = 0; }
            if (x1 >= sw) x1 = sw - 1;
            if (x0 >= sw) x0 = sw - 1;
            const u8* p00 = s + ((size_t)y0 * sw + x0) * 4;
            const u8* p10 = s + ((size_t)y0 * sw + x1) * 4;
            const u8* p01 = s + ((size_t)y1 * sw + x0) * 4;
            const u8* p11 = s + ((size_t)y1 * sw + x1) * 4;
            u8* o = d + ((size_t)dy * dw + dx) * 4;
            for (int c = 0; c < 4; c++) {
                double top = p00[c] * (1 - tx) + p10[c] * tx;
                double bot = p01[c] * (1 - tx) + p11[c] * tx;
                o[c] = (u8)(top * (1 - ty) + bot * ty + 0.5);
            }
        }
    }
}

EXPORT void im_crop(const void* src, int sw, int sh, int x, int y, int w, int h, void* dst) {
    const u8* s = (const u8*)src;
    u8* d = (u8*)dst;
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) {
            int sx = x + dx, sy = y + dy;
            u8* o = d + ((size_t)dy * w + dx) * 4;
            if (sx < 0 || sy < 0 || sx >= sw || sy >= sh) { memset(o, 0, 4); continue; }
            memcpy(o, s + ((size_t)sy * sw + sx) * 4, 4);
        }
    }
}

EXPORT void im_flip_h(const void* src, int w, int h, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            memcpy(d + ((size_t)y * w + x) * 4, s + ((size_t)y * w + (w - 1 - x)) * 4, 4);
}
EXPORT void im_flip_v(const void* src, int w, int h, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    for (int y = 0; y < h; y++)
        memcpy(d + (size_t)y * w * 4, s + (size_t)(h - 1 - y) * w * 4, (size_t)w * 4);
}
/* clockwise 90: dst (w'=h, h'=w), dst(x,y) = src(y, h-1-x)?  src(x,y) -> dst(H-1-y, x) */
EXPORT void im_rot90(const void* src, int w, int h, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    /* dst dims: dw = h, dh = w */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            memcpy(d + ((size_t)x * h + (h - 1 - y)) * 4, s + ((size_t)y * w + x) * 4, 4);
}
EXPORT void im_rot180(const void* src, int w, int h, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            memcpy(d + ((size_t)(h - 1 - y) * w + (w - 1 - x)) * 4, s + ((size_t)y * w + x) * 4, 4);
}
EXPORT void im_rot270(const void* src, int w, int h, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    /* dst dims: dw = h, dh = w; src(x,y) -> dst(y, w-1-x) */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            memcpy(d + ((size_t)(w - 1 - x) * h + y) * 4, s + ((size_t)y * w + x) * 4, 4);
}

/* ---------------- blit / draw ---------------- */
EXPORT void im_blit_opaque(const void* src, int sw, int sh, void* dst, int dw, int dh, int dx, int dy) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    for (int y = 0; y < sh; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= dh) continue;
        for (int x = 0; x < sw; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= dw) continue;
            memcpy(d + ((size_t)ty * dw + tx) * 4, s + ((size_t)y * sw + x) * 4, 4);
        }
    }
}

EXPORT void im_blit_alpha(const void* src, int sw, int sh, int sx, int sy, int cw, int ch,
                          void* dst, int dw, int dh, int dx, int dy) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    for (int y = 0; y < ch; y++) {
        int ssy = sy + y, ty = dy + y;
        if (ssy < 0 || ssy >= sh || ty < 0 || ty >= dh) continue;
        for (int x = 0; x < cw; x++) {
            int ssx = sx + x, tx = dx + x;
            if (ssx < 0 || ssx >= sw || tx < 0 || tx >= dw) continue;
            const u8* sp = s + ((size_t)ssy * sw + ssx) * 4;
            u8* tp = d + ((size_t)ty * dw + tx) * 4;
            int sa = sp[3];
            if (sa == 0) continue;
            if (sa == 255) { memcpy(tp, sp, 4); continue; }
            for (int c = 0; c < 3; c++) {
                tp[c] = (u8)((sp[c] * sa + tp[c] * (255 - sa) + 127) / 255);
            }
            tp[3] = (u8)(sa + (tp[3] * (255 - sa) + 127) / 255);
        }
    }
}

static void put_px(u8* img, int w, int h, int x, int y, int r, int g, int b, int a) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    u8* p = img + ((size_t)y * w + x) * 4;
    p[0] = (u8)b; p[1] = (u8)g; p[2] = (u8)r; p[3] = (u8)a;
}

EXPORT void im_fill_rect(void* img, int w, int h, int x0, int y0, int x1, int y1,
                         int r, int g, int b, int a) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 >= w) x1 = w - 1; if (y1 >= h) y1 = h - 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++)
            put_px((u8*)img, w, h, x, y, r, g, b, a);
}

EXPORT void im_fill_circle(void* img, int w, int h, int cx, int cy, int rad,
                           int r, int g, int b, int a) {
    if (rad < 0) return;
    long long rr = (long long)rad * rad;
    for (int y = cy - rad; y <= cy + rad; y++) {
        for (int x = cx - rad; x <= cx + rad; x++) {
            long long dx = x - cx, dy = y - cy;
            if (dx * dx + dy * dy <= rr) put_px((u8*)img, w, h, x, y, r, g, b, a);
        }
    }
}

EXPORT void im_line(void* img, int w, int h, int x0, int y0, int x1, int y1,
                    int r, int g, int b, int a) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_px((u8*)img, w, h, x0, y0, r, g, b, a);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

EXPORT void im_to_gray(const void* src, int w, int h, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    int n = w * h;
    for (int i = 0; i < n; i++) {
        const u8* p = s + i * 4;
        int r = p[2], g = p[1], b = p[0], a = p[3];
        u8 l = (u8)((r * 299 + g * 587 + b * 114) / 1000);
        d[i * 4] = l; d[i * 4 + 1] = l; d[i * 4 + 2] = l; d[i * 4 + 3] = (u8)a;
    }
}

EXPORT void im_invert(const void* src, int n4, void* dst) {
    const u8* s = (const u8*)src; u8* d = (u8*)dst;
    for (int i = 0; i < n4; i++) {
        d[i * 4] = (u8)(255 - s[i * 4]);
        d[i * 4 + 1] = (u8)(255 - s[i * 4 + 1]);
        d[i * 4 + 2] = (u8)(255 - s[i * 4 + 2]);
        d[i * 4 + 3] = s[i * 4 + 3];
    }
}

/* ---------------- GIF (not supported: no animated GIF decoder) ---------------- */
EXPORT void* gif_open(const void* data, int n, void* out_w, void* out_h, void* out_count) {
    (void)data; (void)n; (void)out_w; (void)out_h; (void)out_count;
    return NULL;
}
EXPORT void* gif_frame(void* g, int idx, void* out_delay) { (void)g; (void)idx; (void)out_delay; return NULL; }
EXPORT void gif_free(void* p) { (void)p; }
EXPORT void gif_close(void* g) { (void)g; }

/* ---------------- WebP (not available) ---------------- */
EXPORT int im_is_webp(const void* data, int n) {
    if (n < 12 || !data) return 0;
    const u8* p = (const u8*)data;
    return memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WEBP", 4) == 0 ? 1 : 0;
}
EXPORT void* im_decode_webp(const void* data, int n, void* out_w, void* out_h) {
    (void)data; (void)n; (void)out_w; (void)out_h;
    return NULL;
}

EXPORT int im_jpeg_orientation(const void* data, int n) {
    /* Minimal EXIF orientation parser. Returns 1 when not found. */
    if (n < 4 || !data) return 1;
    const u8* p = (const u8*)data;
    if (p[0] != 0xFF || p[1] != 0xD8) return 1;
    int i = 2;
    while (i + 4 <= n) {
        if (p[i] != 0xFF) { i++; continue; }
        u8 marker = p[i + 1];
        if (marker == 0xD9 || marker == 0xDA) break;
        int seglen = (p[i + 2] << 8) | p[i + 3];
        if (marker == 0xE1 && seglen >= 16 && i + 4 + 6 <= n && memcmp(p + i + 4, "Exif\0\0", 6) == 0) {
            const u8* tiff = p + i + 10;
            int end = i + 2 + seglen;
            if (end > n) end = n;
            if (tiff + 8 > p + end) return 1;
            int le = (tiff[0] == 'I' && tiff[1] == 'I');
            #define R16(o) ((le ? ((tiff[(o)+1]<<8)|tiff[(o)]) : ((tiff[(o)]<<8)|tiff[(o)+1])))
            #define R32(o) ((le) ? ((unsigned)tiff[(o)] | ((unsigned)tiff[(o)+1]<<8) | ((unsigned)tiff[(o)+2]<<16) | ((unsigned)tiff[(o)+3]<<24)) \
                            : (((unsigned)tiff[(o)]<<24) | ((unsigned)tiff[(o)+1]<<16) | ((unsigned)tiff[(o)+2]<<8) | (unsigned)tiff[(o)+3]))
            if (R16(2) != 42) return 1;
            unsigned ifd = R32(4);
            if (tiff + ifd + 2 > p + end) return 1;
            int entries = R16(ifd);
            for (int k = 0; k < entries; k++) {
                unsigned eo = ifd + 2 + k * 12;
                if (tiff + eo + 12 > p + end) break;
                if (R16(eo) == 0x0112) {
                    int o = R16(eo + 8);
                    return (o >= 1 && o <= 8) ? o : 1;
                }
            }
            #undef R16
            #undef R32
            return 1;
        }
        if (seglen < 2) break;
        i += 2 + seglen;
    }
    return 1;
}
