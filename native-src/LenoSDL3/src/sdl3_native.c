/*
 * sdl3_native.c — macOS (dylib) reimplementation of LenoSDL3's CPU-side
 * rendering helpers (l3_* functions declared in LenoSDL3/lib/sdl3_native.leno).
 *
 * Semantics follow the reference implementations in
 *   LenoSDL3/test/bench_native_rr.leno, bench_native_verts.leno, test_sdl3_native.leno.
 * Vertex layout = SDL_Vertex { float x,y,r,g,b,a,u,v; } (32 bytes).
 * Pixel layout = RGBA8888 u32 (r<<24)|(g<<16)|(b<<8)|a.
 */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define EXPORT __attribute__((visibility("default")))

typedef struct { float x, y, r, g, b, a, u, v; } Vtx;

static inline int roundi(float v) { return (int)lroundf(v); }

EXPORT int l3_version(void) { return 1; }

/* ==================== rrMask ==================== */
EXPORT int l3_rr_mask_size(int M, int lw) {
    int pad = lw > 0 ? 1 : 0;
    return 2 * M + 2 + 2 * pad;
}

EXPORT void l3_rr_mask(void* out, int M, int lw) {
    int pad = lw > 0 ? 1 : 0;
    int N = 2 * M + 2 + 2 * pad;
    uint32_t* b = (uint32_t*)out;
    uint32_t bg = 0xFFFFFF00u; /* white with alpha 0 */
    for (int i = 0; i < N * N; i++) b[i] = bg;
    int half = N / 2;
    float c = (float)(M + 1 + pad);
    float fM = (float)M;
    float fLw = (float)lw;
    float o2 = (fM + 0.5f) * (fM + 0.5f);
    float i2 = (fM - 0.5f) * (fM - 0.5f);
    float kFull = (fM - fLw + 0.5f) * (fM - fLw + 0.5f);
    float kHole = (fM - fLw - 0.5f) * (fM - fLw - 0.5f);
    for (int py = 0; py < half; py++) {
        float dy = (float)py + 0.5f - c;
        if (dy < 0.0f) dy = -dy;
        float qy = dy - 1.0f; if (qy < 0.0f) qy = 0.0f;
        float qy2 = qy * qy;
        int my = N - 1 - py;
        int rowIdx = py * N;
        int rowIdxM = my * N;
        for (int px = 0; px < half; px++) {
            float dx = (float)px + 0.5f - c;
            if (dx < 0.0f) dx = -dx;
            float qx = dx - 1.0f; if (qx < 0.0f) qx = 0.0f;
            float dd2 = qx * qx + qy2;
            if (dd2 >= o2) continue;
            int full = (dd2 <= i2);
            if (lw > 0) {
                if (dd2 <= kHole) continue;
                if (dd2 < kFull) full = 0;
            }
            int a = 255;
            if (!full) {
                float dd = sqrtf(dd2);
                float cov = 0.5f - (dd - fM);
                if (cov < 0.0f) cov = 0.0f;
                if (cov > 1.0f) cov = 1.0f;
                if (lw > 0) {
                    float ci = 0.5f + (dd - (fM - fLw));
                    if (ci < 0.0f) ci = 0.0f;
                    if (ci > 1.0f) ci = 1.0f;
                    cov = cov * ci;
                }
                a = roundi(cov * 255.0f);
            }
            uint32_t col = (255u << 24) | (255u << 16) | (255u << 8) | (uint32_t)a;
            int mx = N - 1 - px;
            b[rowIdx + px] = col;
            b[rowIdx + mx] = col;
            b[rowIdxM + px] = col;
            b[rowIdxM + mx] = col;
        }
    }
}

/* ==================== lineTex ==================== */
EXPORT void l3_line_tex(void* out, int W, int H) {
    uint32_t* p = (uint32_t*)out;
    for (int yy = 0; yy < H; yy++) {
        for (int xx = 0; xx < W; xx++) {
            float d = (((float)xx + 0.5f) / (float)W - 0.5f) * 2.0f;
            if (d < 0.0f) d = -d;
            float cov = 1.0f - d;
            if (cov < 0.0f) cov = 0.0f;
            p[yy * W + xx] = (255u << 24) | (255u << 16) | (255u << 8) | (uint32_t)roundi(cov * 255.0f);
        }
    }
}

/* ==================== pixel buffer ops ==================== */
EXPORT void l3_pixel_fill(void* p, int w, int h, int r, int g, int b, int a) {
    uint32_t* q = (uint32_t*)p;
    uint32_t col = ((uint32_t)(r & 0xFF) << 24) | ((uint32_t)(g & 0xFF) << 16) |
                   ((uint32_t)(b & 0xFF) << 8) | (uint32_t)(a & 0xFF);
    long n = (long)w * (long)h;
    for (long i = 0; i < n; i++) q[i] = col;
}

EXPORT void l3_pixel_fill_span(void* p, int w, int h, int x, int y, int len, int r, int g, int b, int a) {
    if (len <= 0 || y < 0 || y >= h) return;
    int x1 = x + len;
    if (x < 0) x = 0;
    if (x1 > w) x1 = w;
    if (x1 <= x) return;
    uint32_t col = ((uint32_t)(r & 0xFF) << 24) | ((uint32_t)(g & 0xFF) << 16) |
                   ((uint32_t)(b & 0xFF) << 8) | (uint32_t)(a & 0xFF);
    uint32_t* row = (uint32_t*)p + ((long)y * w + x);
    int n = x1 - x;
    for (int i = 0; i < n; i++) row[i] = col;
}

EXPORT void l3_pixel_fill_rect(void* p, int w, int h, int x, int y, int bw, int bh,
                               int r, int g, int b, int a) {
    if (bw <= 0 || bh <= 0) return;
    int x0 = x; if (x0 < 0) x0 = 0;
    int x1 = x + bw; if (x1 > w) x1 = w;
    int y0 = y; if (y0 < 0) y0 = 0;
    int y1 = y + bh; if (y1 > h) y1 = h;
    if (x1 <= x0 || y1 <= y0) return;
    uint32_t col = ((uint32_t)(r & 0xFF) << 24) | ((uint32_t)(g & 0xFF) << 16) |
                   ((uint32_t)(b & 0xFF) << 8) | (uint32_t)(a & 0xFF);
    int n = x1 - x0;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t* row = (uint32_t*)p + ((long)yy * w + x0);
        for (int i = 0; i < n; i++) row[i] = col;
    }
}

/* ==================== AA lines ==================== */
static int push_aa_line_c(void* buf, int vn, float x1, float y1, float x2, float y2,
                          float cr, float cg, float cb, float ca) {
    float dx = x2 - x1;
    float dy = y2 - y1;
    float len = sqrtf(dx * dx + dy * dy);
    if (len <= 0.0001f) return vn;
    float nx = -dy / len;
    float ny = dx / len;
    Vtx* v = (Vtx*)buf + vn;
    for (int k = 0; k < 6; k++) {
        float px = 0.0f, py = 0.0f, uu = 0.0f;
        if (k == 0) { px = x1 + nx; py = y1 + ny; uu = 0.0f; }
        if (k == 1) { px = x2 + nx; py = y2 + ny; uu = 0.0f; }
        if (k == 2) { px = x2 - nx; py = y2 - ny; uu = 1.0f; }
        if (k == 3) { px = x1 + nx; py = y1 + ny; uu = 0.0f; }
        if (k == 4) { px = x2 - nx; py = y2 - ny; uu = 1.0f; }
        if (k == 5) { px = x1 - nx; py = y1 - ny; uu = 1.0f; }
        v[k].x = px; v[k].y = py;
        v[k].r = cr; v[k].g = cg; v[k].b = cb; v[k].a = ca;
        v[k].u = uu; v[k].v = 0.25f;
    }
    return vn + 6;
}

EXPORT int l3_push_aa_line(void* buf, int vn, double x1, double y1, double x2, double y2,
                           double r, double g, double b, double a) {
    return push_aa_line_c(buf, vn, (float)x1, (float)y1, (float)x2, (float)y2,
                          (float)r, (float)g, (float)b, (float)a);
}

EXPORT int l3_edge_aa(void* buf, int vn, const void* p, int segs) {
    const double* q = (const double*)p;
    float x1 = (float)q[0], y1 = (float)q[1], x2 = (float)q[2], y2 = (float)q[3];
    float r1 = (float)q[4], g1 = (float)q[5], b1 = (float)q[6], a1 = (float)q[7];
    float r2 = (float)q[8], g2 = (float)q[9], b2 = (float)q[10], a2 = (float)q[11];
    if (segs <= 0) return vn;
    float fs = (float)segs;
    float dx = (x2 - x1) / fs;
    float dy = (y2 - y1) / fs;
    float dr = (r2 - r1) / fs;
    float dg = (g2 - g1) / fs;
    float db = (b2 - b1) / fs;
    float da = (a2 - a1) / fs;
    for (int i = 0; i < segs; i++) {
        float t0 = (float)i;
        float t1 = (float)(i + 1);
        float mr = r1 + dr * (t0 + t1) * 0.5f;
        float mg = g1 + dg * (t0 + t1) * 0.5f;
        float mb = b1 + db * (t0 + t1) * 0.5f;
        float ma = a1 + da * (t0 + t1) * 0.5f;
        vn = push_aa_line_c(buf, vn, x1 + dx * t0, y1 + dy * t0, x1 + dx * t1, y1 + dy * t1,
                            mr, mg, mb, ma);
    }
    return vn;
}

EXPORT int l3_aa_lines_run(void* out, const void* lines, int start, int count,
                           double cr, double cg, double cb, double ca) {
    const float* ln = (const float*)lines;
    float fcr = (float)cr, fcg = (float)cg, fcb = (float)cb, fca = (float)ca;
    float ex = 0.01f;
    int vn = 0, got = 0;
    for (int i = start; i < count; i++) {
        float x1 = ln[i * 4], y1 = ln[i * 4 + 1], x2 = ln[i * 4 + 2], y2 = ln[i * 4 + 3];
        if ((y2 - y1) < ex && (y1 - y2) < ex) break;
        if ((x2 - x1) < ex && (x1 - x2) < ex) break;
        vn = push_aa_line_c(out, vn, x1, y1, x2, y2, fcr, fcg, fcb, fca);
        got++;
    }
    return got;
}

/* ==================== pie ==================== */
static int pie_segs_c(float a0, float a1) {
    float span = a1 - a0;
    if (span >= 360.0f) span = 359.999f;
    if (span <= 0.0f) return 0;
    int segs = (int)(span / 6.0f);
    if (segs < 6) segs = 6;
    if (segs > 120) segs = 120;
    return segs;
}

EXPORT int l3_pie_segs(double a0, double a1) { return pie_segs_c((float)a0, (float)a1); }

EXPORT int l3_pie_body(void* out, double cx_, double cy_, double r_, double a0_, double a1_,
                       int cr, int cg, int cb, int ca, int soft) {
    float cx = (float)cx_, cy = (float)cy_, r = (float)r_, a0 = (float)a0_, a1 = (float)a1_;
    float span = a1 - a0;
    if (span >= 360.0f) span = 359.999f;
    if (span <= 0.0f) return 0;
    float fr = (float)cr / 255.0f, fg = (float)cg / 255.0f;
    float fb = (float)cb / 255.0f, fa = (float)ca / 255.0f;
    float rf = soft != 0 ? r - 0.5f : r;
    int segs = pie_segs_c(a0, a1);
    if (segs <= 0) return 0;
    float d2r = 3.14159265f / 180.0f;
    Vtx* v = (Vtx*)out;
    for (int i = 0; i < segs; i++) {
        float p1 = a0 + span * (float)i / (float)segs;
        float p2 = a0 + span * (float)(i + 1) / (float)segs;
        int vi = i * 3;
        v[vi].x = cx; v[vi].y = cy;
        v[vi].r = fr; v[vi].g = fg; v[vi].b = fb; v[vi].a = fa;
        v[vi + 1].x = cx + rf * cosf(p1 * d2r);
        v[vi + 1].y = cy + rf * sinf(p1 * d2r);
        v[vi + 1].r = fr; v[vi + 1].g = fg; v[vi + 1].b = fb; v[vi + 1].a = fa;
        v[vi + 2].x = cx + rf * cosf(p2 * d2r);
        v[vi + 2].y = cy + rf * sinf(p2 * d2r);
        v[vi + 2].r = fr; v[vi + 2].g = fg; v[vi + 2].b = fb; v[vi + 2].a = fa;
    }
    return segs * 3;
}

EXPORT int l3_pie_rim(void* out, double cx_, double cy_, double r_, double a0_, double a1_,
                      int cr, int cg, int cb, int ca, int soft) {
    if (soft == 0) return 0;
    float cx = (float)cx_, cy = (float)cy_, r = (float)r_, a0 = (float)a0_, a1 = (float)a1_;
    float span = a1 - a0;
    if (span >= 360.0f) span = 359.999f;
    if (span <= 0.0f) return 0;
    float fr = (float)cr / 255.0f, fg = (float)cg / 255.0f;
    float fb = (float)cb / 255.0f, fa = (float)ca / 255.0f;
    float rf = r - 0.5f;
    int segs = pie_segs_c(a0, a1);
    if (segs <= 0) return 0;
    float d2r = 3.14159265f / 180.0f;
    int vn = 0;
    for (int i = 0; i < segs; i++) {
        float p1 = a0 + span * (float)i / (float)segs;
        float p2 = a0 + span * (float)(i + 1) / (float)segs;
        vn = push_aa_line_c(out, vn,
                            cx + rf * cosf(p1 * d2r), cy + rf * sinf(p1 * d2r),
                            cx + rf * cosf(p2 * d2r), cy + rf * sinf(p2 * d2r),
                            fr, fg, fb, fa);
    }
    vn = push_aa_line_c(out, vn, cx, cy,
                        cx + rf * cosf(a0 * d2r), cy + rf * sinf(a0 * d2r), fr, fg, fb, fa);
    return vn;
}

/* ==================== mask9 ==================== */
EXPORT int l3_mask9_verts(void* out, int M, double x_, double y_, double w_, double h_,
                          double r_, double corner_, double cr, double cg, double cb, double ca) {
    float x = (float)x_, y = (float)y_, w = (float)w_, h = (float)h_;
    float r = (float)r_, corner = (float)corner_;
    float fcr = (float)cr, fcg = (float)cg, fcb = (float)cb, fca = (float)ca;
    int N = 2 * M + 2;
    float inv = 1.0f / (float)N;
    float ox = x + r - corner;
    float oy = y + r - corner;
    float midW = w - 2.0f * r;
    float midH = h - 2.0f * r;
    Vtx* verts = (Vtx*)out;
    int vn = 0;
    for (int cc = 0; cc < 3; cc++) {
        float sx = 0.0f;
        float sw2 = (float)M;
        if (cc == 1) { sx = (float)M; sw2 = 2.0f; }
        if (cc == 2) { sx = (float)(M + 2); }
        float dx = ox;
        float dw2 = corner;
        if (cc == 1) { dx = x + r; dw2 = midW; }
        if (cc == 2) { dx = x + w - r; }
        for (int rr = 0; rr < 3; rr++) {
            float sy = 0.0f;
            float sh2 = (float)M;
            if (rr == 1) { sy = (float)M; sh2 = 2.0f; }
            if (rr == 2) { sy = (float)(M + 2); }
            float dy = oy;
            float dh2 = corner;
            if (rr == 1) { dy = y + r; dh2 = midH; }
            if (rr == 2) { dy = y + h - r; }
            if (dw2 <= 0.0f) dw2 = 0.0f;
            if (dh2 <= 0.0f) dh2 = 0.0f;
            float u0 = sx * inv;
            float u1 = (sx + sw2) * inv;
            float v0 = sy * inv;
            float v1 = (sy + sh2) * inv;
            Vtx* q = verts + vn;
            q[0].x = dx; q[0].y = dy; q[0].u = u0; q[0].v = v0;
            q[1].x = dx + dw2; q[1].y = dy; q[1].u = u1; q[1].v = v0;
            q[2].x = dx + dw2; q[2].y = dy + dh2; q[2].u = u1; q[2].v = v1;
            q[3].x = dx; q[3].y = dy + dh2; q[3].u = u0; q[3].v = v1;
            for (int k = 0; k < 4; k++) {
                q[k].r = fcr; q[k].g = fcg; q[k].b = fcb; q[k].a = fca;
            }
            vn += 4;
        }
    }
    return vn;
}

/* ==================== text batch ==================== */
EXPORT void l3_tex_batch_verts(void* vers, void* idxPtr, const void* entries, int count) {
    Vtx* verts = (Vtx*)vers;
    int32_t* idx = (int32_t*)idxPtr;
    const float* coords = (const float*)entries;
    for (int k = 0; k < count; k++) {
        int off = k * 9;
        float dx = coords[off];
        float dy = coords[off + 1];
        float dw = coords[off + 2];
        float dh = coords[off + 3];
        float alpha = coords[off + 4];
        float eu0 = coords[off + 5];
        float ev0 = coords[off + 6];
        float eu1 = coords[off + 7];
        float ev1 = coords[off + 8];
        int vi = k * 4;
        Vtx* q = verts + vi;
        q[0].x = dx; q[0].y = dy; q[0].r = 1.0f; q[0].g = 1.0f; q[0].b = 1.0f; q[0].a = alpha; q[0].u = eu0; q[0].v = ev0;
        q[1].x = dx + dw; q[1].y = dy; q[1].r = 1.0f; q[1].g = 1.0f; q[1].b = 1.0f; q[1].a = alpha; q[1].u = eu1; q[1].v = ev0;
        q[2].x = dx + dw; q[2].y = dy + dh; q[2].r = 1.0f; q[2].g = 1.0f; q[2].b = 1.0f; q[2].a = alpha; q[2].u = eu1; q[2].v = ev1;
        q[3].x = dx; q[3].y = dy + dh; q[3].r = 1.0f; q[3].g = 1.0f; q[3].b = 1.0f; q[3].a = alpha; q[3].u = eu0; q[3].v = ev1;
        int ioff = k * 6;
        idx[ioff] = vi; idx[ioff + 1] = vi + 1; idx[ioff + 2] = vi + 2;
        idx[ioff + 3] = vi; idx[ioff + 4] = vi + 2; idx[ioff + 5] = vi + 3;
    }
}

/* ==================== gradients ==================== */
static int mixC(int a, int b, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF, aa2 = (a >> 24) & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb2 = b & 0xFF, ba = (b >> 24) & 0xFF;
    int rr = (int)((float)ar + ((float)br - (float)ar) * t);
    int gg = (int)((float)ag + ((float)bg - (float)ag) * t);
    int bl = (int)((float)ab + ((float)bb2 - (float)ab) * t);
    int al = (int)((float)aa2 + ((float)ba - (float)aa2) * t);
    return (al << 24) | (rr << 16) | (gg << 8) | bl;
}

static void rgba_f(int c, float alphaScale, float out[4]) {
    int aa = (c >> 24) & 0xFF;
    int rr = (c >> 16) & 0xFF;
    int gg = (c >> 8) & 0xFF;
    int bb = c & 0xFF;
    if (alphaScale < 1.0f) aa = (int)((float)aa * alphaScale);
    out[0] = (float)rr / 255.0f;
    out[1] = (float)gg / 255.0f;
    out[2] = (float)bb / 255.0f;
    out[3] = (float)aa / 255.0f;
}

EXPORT int l3_grad_rounded_quads(void* out, int max_quads, double x_, double y_, double w_, double h_,
                                 double rad_, int c1, int c2, int dir, double alphaScale_) {
    float x = (float)x_, y = (float)y_, w = (float)w_, h = (float)h_, rad = (float)rad_;
    float alphaScale = (float)alphaScale_;
    if (w <= 0.0f || h <= 0.0f) return 0;
    if (rad > w * 0.5f) rad = w * 0.5f;
    if (rad > h * 0.5f) rad = h * 0.5f;
    float step = 1.0f;
    if (h > 200.0f) step = 2.0f;
    float yy = y;
    int qn = 0;
    Vtx* verts = (Vtx*)out;
    while (yy < y + h) {
        float hh = step;
        if (yy + hh > y + h) hh = y + h - yy;
        float inset = 0.0f;
        float mid = yy + hh * 0.5f;
        if (mid < y + rad) {
            float d = (y + rad) - mid;
            float q = rad * rad - d * d;
            if (q < 0.0f) q = 0.0f;
            inset = rad - sqrtf(q);
        } else if (mid > y + h - rad) {
            float d2 = mid - (y + h - rad);
            float q2 = rad * rad - d2 * d2;
            if (q2 < 0.0f) q2 = 0.0f;
            inset = rad - sqrtf(q2);
        }
        if (inset < 0.0f) inset = 0.0f;
        float rx = x + inset;
        float rw = w - 2.0f * inset;
        if (rw > 0.5f) {
            if (qn >= max_quads) return -1;
            float t0 = (yy - y) / h;
            float t1 = (yy + hh - y) / h;
            if (t1 > 1.0f) t1 = 1.0f;
            int mc1 = 0, mc2 = 0, d = dir;
            if (dir == 1) {
                float lt = (rx - x) / w;
                float rt = (rx + rw - x) / w;
                mc1 = mixC(c1, c2, lt);
                mc2 = mixC(c1, c2, rt);
                d = 1;
            } else {
                mc1 = mixC(c1, c2, t0);
                mc2 = mixC(c1, c2, t1);
                d = 0;
            }
            float col1[4], col2[4];
            rgba_f(mc1, alphaScale, col1);
            rgba_f(mc2, alphaScale, col2);
            float x2 = rx + rw;
            float y2 = yy + hh;
            Vtx* q = verts + qn * 6;
            q[0].x = rx; q[0].y = yy; q[0].u = 0.0f; q[0].v = 0.0f;
            q[1].x = x2; q[1].y = yy; q[1].u = 0.0f; q[1].v = 0.0f;
            q[2].x = x2; q[2].y = y2; q[2].u = 0.0f; q[2].v = 0.0f;
            q[3].x = rx; q[3].y = yy; q[3].u = 0.0f; q[3].v = 0.0f;
            q[4].x = x2; q[4].y = y2; q[4].u = 0.0f; q[4].v = 0.0f;
            q[5].x = rx; q[5].y = y2; q[5].u = 0.0f; q[5].v = 0.0f;
            for (int k = 0; k < 6; k++) q[k].r = q[k].g = q[k].b = q[k].a = 0.0f;
            if (d == 1) {
                int i1a[3] = {0, 3, 5}, i2a[3] = {1, 2, 4};
                for (int k = 0; k < 3; k++) {
                    q[i1a[k]].r = col1[0]; q[i1a[k]].g = col1[1]; q[i1a[k]].b = col1[2]; q[i1a[k]].a = col1[3];
                    q[i2a[k]].r = col2[0]; q[i2a[k]].g = col2[1]; q[i2a[k]].b = col2[2]; q[i2a[k]].a = col2[3];
                }
            } else {
                int i1a[3] = {0, 1, 3}, i2a[3] = {2, 4, 5};
                for (int k = 0; k < 3; k++) {
                    q[i1a[k]].r = col1[0]; q[i1a[k]].g = col1[1]; q[i1a[k]].b = col1[2]; q[i1a[k]].a = col1[3];
                    q[i2a[k]].r = col2[0]; q[i2a[k]].g = col2[1]; q[i2a[k]].b = col2[2]; q[i2a[k]].a = col2[3];
                }
            }
            qn++;
        }
        yy = yy + step;
    }
    return qn;
}

EXPORT void l3_grad_rect_verts(void* out, double x_, double y_, double w_, double h_,
                               int c1, int c2, int dir, double alphaScale_) {
    float x = (float)x_, y = (float)y_, w = (float)w_, h = (float)h_;
    float alphaScale = (float)alphaScale_;
    float col1[4], col2[4];
    rgba_f(c1, alphaScale, col1);
    rgba_f(c2, alphaScale, col2);
    float x2 = x + w, y2 = y + h;
    Vtx* q = (Vtx*)out;
    q[0].x = x;  q[0].y = y;
    q[1].x = x2; q[1].y = y;
    q[2].x = x2; q[2].y = y2;
    q[3].x = x;  q[3].y = y;
    q[4].x = x2; q[4].y = y2;
    q[5].x = x;  q[5].y = y2;
    for (int k = 0; k < 6; k++) { q[k].u = 0.0f; q[k].v = 0.0f; }
    int i1a[3], i2a[3];
    if (dir == 1) { i1a[0] = 0; i1a[1] = 3; i1a[2] = 5; i2a[0] = 1; i2a[1] = 2; i2a[2] = 4; }
    else { i1a[0] = 0; i1a[1] = 1; i1a[2] = 3; i2a[0] = 2; i2a[1] = 4; i2a[2] = 5; }
    for (int k = 0; k < 3; k++) {
        q[i1a[k]].r = col1[0]; q[i1a[k]].g = col1[1]; q[i1a[k]].b = col1[2]; q[i1a[k]].a = col1[3];
        q[i2a[k]].r = col2[0]; q[i2a[k]].g = col2[1]; q[i2a[k]].b = col2[2]; q[i2a[k]].a = col2[3];
    }
}

/* ==================== clip ==================== */
EXPORT int l3_clip_intersect(const void* cur_, const void* rect_, void* out_) {
    const int32_t* cur = (const int32_t*)cur_;
    const int32_t* rect = (const int32_t*)rect_;
    int32_t* out = (int32_t*)out_;
    int x0 = cur[0] > rect[0] ? cur[0] : rect[0];
    int y0 = cur[1] > rect[1] ? cur[1] : rect[1];
    int cx1 = cur[0] + cur[2], cy1 = cur[1] + cur[3];
    int rx1 = rect[0] + rect[2], ry1 = rect[1] + rect[3];
    int x1 = cx1 < rx1 ? cx1 : rx1;
    int y1 = cy1 < ry1 ? cy1 : ry1;
    int w = x1 - x0; if (w < 0) w = 0;
    int h = y1 - y0; if (h < 0) h = 0;
    if (x0 == cur[0] && y0 == cur[1] && w == cur[2] && h == cur[3]) return 0;
    out[0] = x0; out[1] = y0; out[2] = w; out[3] = h;
    return 1;
}

/* ==================== tri fill ==================== */
EXPORT int l3_tri_fill(void* bodyOut, void* rimOut, const void* p, int blendOk, int grad, void* rimCountOut) {
    const double* pp = (const double*)p;
    float x0 = (float)pp[0], y0 = (float)pp[1];
    float x1 = (float)pp[2], y1 = (float)pp[3];
    float x2 = (float)pp[4], y2 = (float)pp[5];
    float r0 = (float)pp[6], g0 = (float)pp[7], b0 = (float)pp[8], a0 = (float)pp[9];
    float r1c = (float)pp[10], g1c = (float)pp[11], b1c = (float)pp[12], a1c = (float)pp[13];
    float r2c = (float)pp[14], g2c = (float)pp[15], b2c = (float)pp[16], a2c = (float)pp[17];
    *(int32_t*)rimCountOut = 0;
    double area2 = (double)(x1 - x0) * (double)(y2 - y0) - (double)(x2 - x0) * (double)(y1 - y0);
    double area = fabs(area2) * 0.5;
    if (area <= 0.0001) return 0;
    Vtx* body = (Vtx*)bodyOut;
    /* side lengths: a opposite P0, b opposite P1, c opposite P2 */
    double a = hypot((double)x2 - x1, (double)y2 - y1);
    double b = hypot((double)x0 - x2, (double)y0 - y2);
    double c = hypot((double)x1 - x0, (double)y1 - y0);
    double per = a + b + c;
    double ix = (a * x0 + b * x1 + c * x2) / per;
    double iy = (a * y0 + b * y1 + c * y2) / per;
    double rin = 2.0 * area / per;

    float qx[3], qy[3];
    if (rin <= 0.75 || !blendOk) {
        qx[0] = x0; qy[0] = y0;
        qx[1] = x1; qy[1] = y1;
        qx[2] = x2; qy[2] = y2;
    } else {
        double k = (rin - 0.5) / rin;
        float px[3] = {x0, x1, x2}, py[3] = {y0, y1, y2};
        for (int i = 0; i < 3; i++) {
            qx[i] = (float)(ix + ((double)px[i] - ix) * k);
            qy[i] = (float)(iy + ((double)py[i] - iy) * k);
        }
    }
    body[0].x = qx[0]; body[0].y = qy[0]; body[0].r = r0; body[0].g = g0; body[0].b = b0; body[0].a = a0; body[0].u = 0; body[0].v = 0;
    body[1].x = qx[1]; body[1].y = qy[1]; body[1].r = r1c; body[1].g = g1c; body[1].b = b1c; body[1].a = a1c; body[1].u = 0; body[1].v = 0;
    body[2].x = qx[2]; body[2].y = qy[2]; body[2].r = r2c; body[2].g = g2c; body[2].b = b2c; body[2].a = a2c; body[2].u = 0; body[2].v = 0;

    int vn = 0;
    if (blendOk && rin > 0.75) {
        float cr[3] = {r0, r1c, r2c}, cg[3] = {g0, g1c, g2c}, cb[3] = {b0, b1c, b2c}, ca[3] = {a0, a1c, a2c};
        int segPer = 1;
        if (grad) {
            float maxLen = 0.0f;
            for (int e = 0; e < 3; e++) {
                int i = e, j = (e + 1) % 3;
                float elen = hypotf(qx[j] - qx[i], qy[j] - qy[i]);
                if (elen > maxLen) maxLen = elen;
            }
            segPer = (int)(maxLen / 6.0f);
            if (segPer < 1) segPer = 1;
            if (segPer > 24) segPer = 24;
        }
        for (int e = 0; e < 3; e++) {
            int i = e, j = (e + 1) % 3;
            double ep[12] = { qx[i], qy[i], qx[j], qy[j], cr[i], cg[i], cb[i], ca[i], cr[j], cg[j], cb[j], ca[j] };
            vn = l3_edge_aa(rimOut, vn, ep, segPer);
        }
    }
    *(int32_t*)rimCountOut = vn;
    return 3;
}

/* ==================== rounded-rect fallback geometry ==================== */
static int rr_segs(float r) {
    int segs = (int)(r * 1.5707963f) + 1;
    if (segs < 4) segs = 4;
    if (segs > 48) segs = 48;
    return segs;
}

EXPORT int l3_rr_fan_verts(void* out, double x_, double y_, double w_, double h_, double r_,
                           double cr, double cg, double cb, double ca) {
    float x = (float)x_, y = (float)y_, w = (float)w_, h = (float)h_, r = (float)r_;
    float fcr = (float)cr, fcg = (float)cg, fcb = (float)cb, fca = (float)ca;
    if (r < 0.0f) r = 0.0f;
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    int segs = rr_segs(r);
    float fr = r + 0.5f;
    float cx[4] = { x + r, x + w - r, x + w - r, x + r };
    float cy[4] = { y + r, y + r, y + h - r, y + h - r };
    float a0[4] = { 3.14159265f, 4.71238898f, 0.0f, 1.57079633f };
    Vtx* v = (Vtx*)out;
    int vn = 0;
    for (int c = 0; c < 4; c++) {
        float a = a0[c];
        for (int i = 0; i < segs; i++) {
            float p1 = a + (1.57079633f) * (float)i / (float)segs;
            float p2 = a + (1.57079633f) * (float)(i + 1) / (float)segs;
            Vtx* q = v + vn;
            q[0].x = cx[c]; q[0].y = cy[c];
            q[0].r = fcr; q[0].g = fcg; q[0].b = fcb; q[0].a = fca;
            q[0].u = 0; q[0].v = 0;
            q[1].x = cx[c] + fr * cosf(p1); q[1].y = cy[c] + fr * sinf(p1);
            q[1].r = fcr; q[1].g = fcg; q[1].b = fcb; q[1].a = fca;
            q[1].u = 0; q[1].v = 0;
            q[2].x = cx[c] + fr * cosf(p2); q[2].y = cy[c] + fr * sinf(p2);
            q[2].r = fcr; q[2].g = fcg; q[2].b = fcb; q[2].a = fca;
            q[2].u = 0; q[2].v = 0;
            vn += 3;
        }
    }
    return vn;
}

EXPORT int l3_rr_ring_pts(void* out, double x_, double y_, double w_, double h_, double r_) {
    float x = (float)x_, y = (float)y_, w = (float)w_, h = (float)h_, r = (float)r_;
    if (r < 0.0f) r = 0.0f;
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    int segs = rr_segs(r);
    float cx[4] = { x + r, x + w - r, x + w - r, x + r };
    float cy[4] = { y + r, y + r, y + h - r, y + h - r };
    float a0[4] = { 3.14159265f, 4.71238898f, 0.0f, 1.57079633f };
    float* pts = (float*)out;
    int total = 0;
    for (int c = 0; c < 4; c++) {
        for (int i = 0; i <= segs; i++) {
            float a = a0[c] + 1.57079633f * (float)i / (float)segs;
            pts[total * 2] = cx[c] + r * cosf(a);
            pts[total * 2 + 1] = cy[c] + r * sinf(a);
            total++;
        }
    }
    /* close path */
    pts[total * 2] = pts[0];
    pts[total * 2 + 1] = pts[1];
    total++;
    return total;
}

/* ==================== text tools ==================== */
EXPORT int l3_leading_ws(const void* s_, int n) {
    const unsigned char* s = (const unsigned char*)s_;
    int i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    return i;
}

#define CPW_CAP 8192
typedef struct { int used; int cp; float w; } CpwEnt;
typedef struct { CpwEnt e[CPW_CAP]; } CpwTable;

EXPORT void* l3_cpw_new(void) {
    return calloc(1, sizeof(CpwTable));
}
EXPORT void l3_cpw_free(void* t) { free(t); }

static int cpw_slot(CpwTable* t, int cp) {
    unsigned h = (unsigned)cp * 2654435761u;
    h ^= h >> 15;
    for (int probe = 0; probe < CPW_CAP; probe++) {
        int idx = (int)((h + (unsigned)probe) % CPW_CAP);
        if (!t->e[idx].used) return idx;
        if (t->e[idx].cp == cp) return idx;
    }
    return -1;
}

EXPORT double l3_cpw_get(void* t_, int cp) {
    CpwTable* t = (CpwTable*)t_;
    if (!t) return -1.0;
    int idx = cpw_slot(t, cp);
    if (idx < 0 || !t->e[idx].used) return -1.0;
    return (double)t->e[idx].w;
}

EXPORT void l3_cpw_set(void* t_, int cp, double w) {
    CpwTable* t = (CpwTable*)t_;
    if (!t) return;
    int idx = cpw_slot(t, cp);
    if (idx < 0) return;
    t->e[idx].used = 1;
    t->e[idx].cp = cp;
    t->e[idx].w = (float)w;
}

EXPORT int l3_wrap_line(const void* s_, int n, const void* asciiW_, void* cpwT_, double maxW_,
                        void* outBreaks_, int outCap) {
    const unsigned char* s = (const unsigned char*)s_;
    const double* asciiW = (const double*)asciiW_;
    CpwTable* cpw = (CpwTable*)cpwT_;
    float maxW = (float)maxW_;
    int32_t* out = (int32_t*)outBreaks_;
    int breaks = 0;
    int charIdx = 0;
    int lastBreak = 0;
    float curW = 0.0f;
    int i = 0;
    if (n < 0) n = (int)strlen((const char*)s);
    while (i < n) {
        unsigned char c = s[i];
        float w;
        int adv = 1;
        if (c < 0x80) {
            if (!asciiW) return -(int)(c + 3);
            w = (float)asciiW[c];
            if (w < 0.0f) return -(int)(c + 3);
        } else {
            int cp = 0xFFFD;
            if ((c & 0xE0) == 0xC0 && i + 1 < n) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); adv = 2; }
            else if ((c & 0xF0) == 0xE0 && i + 2 < n) { cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); adv = 3; }
            else if ((c & 0xF8) == 0xF0 && i + 3 < n) { cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F); adv = 4; }
            else return -1;
            double dw = cpw ? l3_cpw_get(cpw, cp) : -1.0;
            if (dw < 0.0) return -(cp + 1000);
            w = (float)dw;
        }
        if (charIdx > lastBreak && curW + w > maxW) {
            if (breaks >= outCap) return -2;
            out[breaks++] = charIdx;
            lastBreak = charIdx;
            curW = 0.0f;
        }
        curW += w;
        charIdx++;
        i += adv;
    }
    if (charIdx > lastBreak) {
        if (breaks >= outCap) return -2;
        out[breaks++] = charIdx;
    }
    return breaks;
}
