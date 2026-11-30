#include "liquid.h"

#include <math.h>
#include <string.h>

uint32_t liq_mix(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0;
    for (int s = 0; s <= 16; s += 8) {
        const float ca = (float)((a >> s) & 0xFF), cb = (float)((b >> s) & 0xFF);
        out |= (uint32_t)(ca + (cb - ca) * t + .5f) << s;
    }
    return out;
}

uint16_t liq_rgb565(uint32_t rgb, bool swap) {
    const uint16_t c = (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
    return swap ? (uint16_t)((c >> 8) | (c << 8)) : c;
}

// 格点上的随机值：由种子、层、格点坐标算出来，不用存表（省内部 RAM）
static float lattice(uint32_t seed, int o, int x, int y) {
    uint32_t h = seed ^ ((uint32_t)o * 0x9E3779B1u) ^ ((uint32_t)x * 0x85EBCA77u) ^ ((uint32_t)y * 0xC2B2AE3Du);
    h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
    return (float)(h >> 8) / 16777216.f;
}

void liq_make_noise(uint8_t *noise, uint32_t seed) {
    static const int grid[4] = {4, 8, 16, 32};
    static const float amp[4] = {.5f, .27f, .15f, .08f};
    float acc[LIQ_NOISE];  // 一行一行累加；先求最小最大，第二遍再拉伸到 0..255
    float mn = 1e9f, mx = -1e9f;
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < LIQ_NOISE; y++) {
            memset(acc, 0, sizeof(acc));
            for (int o = 0; o < 4; o++) {
                const int g = grid[o];
                const float cell = (float)LIQ_NOISE / (float)g, gy = (float)y / cell;
                const int y0 = (int)gy, ya = y0 % g, yb = (y0 + 1) % g;
                const float fy = gy - (float)y0, sy = fy * fy * (3 - 2 * fy);
                for (int x = 0; x < LIQ_NOISE; x++) {
                    const float gx = (float)x / cell;
                    const int x0 = (int)gx, xa = x0 % g, xb = (x0 + 1) % g;
                    const float fx = gx - (float)x0, sx = fx * fx * (3 - 2 * fx);
                    const float a = lattice(seed, o, xa, ya), b = lattice(seed, o, xb, ya);
                    const float c = lattice(seed, o, xa, yb), d = lattice(seed, o, xb, yb);
                    const float top = a + (b - a) * sx, bot = c + (d - c) * sx;
                    acc[x] += amp[o] * (top + (bot - top) * sy);
                }
            }
            for (int x = 0; x < LIQ_NOISE; x++) {
                if (pass == 0) {
                    if (acc[x] < mn) mn = acc[x];
                    if (acc[x] > mx) mx = acc[x];
                } else {
                    const float v = (acc[x] - mn) / (mx - mn) * 255.f + .5f;
                    noise[y * LIQ_NOISE + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
                }
            }
        }
    }
}

void liq_make_lut(uint16_t *lut, const uint32_t *rgb, const float *at, int n, bool swap) {
    for (int i = 0; i < 256; i++) {
        const float t = (float)i / 255.f;
        int k = 0;
        while (k < n - 2 && t > at[k + 1]) k++;
        float u = (t - at[k]) / (at[k + 1] - at[k]);
        u = u < 0 ? 0 : u > 1 ? 1 : u;
        lut[i] = liq_rgb565(liq_mix(rgb[k], rgb[k + 1], u), swap);
    }
}

// 双线性取样，u、v 以纹理像素为单位，已经加过足够大的正数（取整就是向下取整）
static inline float samp(const uint8_t *n, float u, float v) {
    const int x0 = (int)u, y0 = (int)v;
    const float fx = u - (float)x0, fy = v - (float)y0;
    const int xa = x0 & (LIQ_NOISE - 1), xb = (x0 + 1) & (LIQ_NOISE - 1);
    const int ya = (y0 & (LIQ_NOISE - 1)) * LIQ_NOISE, yb = ((y0 + 1) & (LIQ_NOISE - 1)) * LIQ_NOISE;
    const float a = n[ya + xa], b = n[ya + xb], c = n[yb + xa], d = n[yb + xb];
    return (a + (b - a) * fx + (c - a + (a - b + d - c) * fx) * fy) * (1.f / 255.f);
}

void liq_render(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride, int cx,
                int cy) {
    liq_render_rect(noise, lut, f, dst, stride, 0, 0, 1 << 30, cx, cy);
}

void liq_render_rect(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride,
                     int x0, int y0, int y1, int cx, int cy) {
    const int H = LIQ_R / 2;                               // 半分辨率的半径
    const float s1 = 1.f / 3.4f, s2 = 1.f / 1.7f;          // 两层噪声的尺度（纹理像素 / 屏幕像素）
    const float ca = cosf(.65f), sa = sinf(.65f);          // 第二层转一个角，免得两层对齐
    const float off = 8192.f;                              // 128 的倍数：保证取样坐标是正数
    const float inv_r2 = 1.f / ((float)LIQ_R * LIQ_R), inv_r = 1.f / (float)LIQ_R;
    const float g_inv = 1.f / (175.f * 175.f), amp = f->amp * 1.6f;
    const float d2x = f->dx * 1.4f, d2y = f->dy * 1.4f;
    for (int hy = -H; hy < H; hy++) {
        const int ra = cy + 2 * hy, rb = ra + 1;  // 这一个半分辨率行对应的两行
        if (rb < y0 || ra >= y1) continue;
        const float Y = (float)(2 * hy + 1);
        const float hh = (float)H * H - ((float)hy + .5f) * ((float)hy + .5f);
        if (hh <= 0) continue;
        const int hx_max = (int)sqrtf(hh);
        float X = (float)(-2 * hx_max + 1);
        // 第一层：x 每走 2 像素，u1 加 2·s1
        float u1 = (X - f->dx + f->f1x) * s1 + off;
        const float v1 = (Y - f->dy + f->f1y) * s1 + off;
        // 第二层：旋转后的坐标，x 每走 2 像素各加一个常数
        const float xr = X - d2x, yr = Y - d2y;
        float u2 = (xr * ca - yr * sa + f->f2x) * s2 + off;
        float v2 = (xr * sa + yr * ca + f->f2y) * s2 + off;
        const float du1 = 2 * s1, du2 = 2 * ca * s2, dv2 = 2 * sa * s2;
        const float baseY = .12f - .05f * Y * inv_r;
        const float eyy = (Y - f->gy) * (Y - f->gy);
        const int xl = cx - 2 * hx_max - x0;
        uint16_t *row0 = ra >= y0 && ra < y1 ? dst + (ra - y0) * stride + xl : NULL;
        uint16_t *row1 = rb >= y0 && rb < y1 ? dst + (rb - y0) * stride + xl : NULL;
        for (int i = 0; i < 2 * hx_max; i++, X += 2, u1 += du1, u2 += du2, v2 += dv2) {
            const float n = samp(noise, u1, v1) * .62f + samp(noise, u2, v2) * .38f;
            float v = baseY + .42f * (1.f - (X * X + Y * Y) * inv_r2) + amp * (n - .5f);
            if (f->glow > 0) {
                const float ex = X - f->gx, g = 1.f - (ex * ex + eyy) * g_inv;
                if (g > 0) v += f->glow * g * g;
            }
            const int k = (int)(v * 255.f);
            const uint16_t c = lut[k < 0 ? 0 : k > 255 ? 255 : k];
            if (row0) row0[2 * i] = c, row0[2 * i + 1] = c;
            if (row1) row1[2 * i] = c, row1[2 * i + 1] = c;
        }
    }
}

void liq_blend_rgb565a8(uint16_t *dst, int stride, int x, int y, const uint8_t *src, int w, int h, int opa, bool swap) {
    if (opa <= 0) return;
    if (opa > 255) opa = 255;
    const uint16_t *rgb = (const uint16_t *)src;
    const uint8_t *alpha = src + (size_t)w * h * 2;
    for (int j = 0; j < h; j++) {
        uint16_t *d = dst + (y + j) * stride + x;
        const uint16_t *s = rgb + j * w;
        const uint8_t *a = alpha + j * w;
        for (int i = 0; i < w; i++) {
            const int k = (a[i] * opa * 257 + 32768) >> 16;  // a·opa/255 四舍五入，0..255
            if (!k) continue;
            const uint16_t sc = s[i];
            if (k >= 255) {
                d[i] = swap ? (uint16_t)((sc >> 8) | (sc << 8)) : sc;
                continue;
            }
            const uint16_t dc = swap ? (uint16_t)((d[i] >> 8) | (d[i] << 8)) : d[i];
            const int r = ((sc >> 11) * k + (dc >> 11) * (255 - k)) / 255;
            const int g = (((sc >> 5) & 63) * k + ((dc >> 5) & 63) * (255 - k)) / 255;
            const int b = ((sc & 31) * k + (dc & 31) * (255 - k)) / 255;
            const uint16_t c = (uint16_t)((r << 11) | (g << 5) | b);
            d[i] = swap ? (uint16_t)((c >> 8) | (c << 8)) : c;
        }
    }
}

void liq_paint_rim(uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, int rim_out, uint32_t edge,
                   uint32_t paper, uint32_t outer, uint32_t outside, bool swap) {
    const uint16_t c_out = liq_rgb565(outside, swap), c_edge = liq_rgb565(edge, swap);
    const float r_in = (float)(LIQ_R - LIQ_SEAM);
    for (int j = 0; j < h; j++) {
        const float dy = (float)(y0 + j) + .5f - (float)cy;
        // 这一行里一定在 r_in 以内的那段（少算 1 像素保险），整段跳过
        const float in2 = r_in * r_in - dy * dy;
        int skip_a = 1 << 30, skip_b = -(1 << 30);
        if (in2 > 4.f) {
            const float hw = sqrtf(in2) - 1.f;
            skip_a = (int)ceilf((float)cx - hw - .5f), skip_b = (int)floorf((float)cx + hw - .5f);
        }
        uint16_t *row = dst + j * stride;
        for (int i = 0; i < w; i++) {
            const int x = x0 + i;
            if (x >= skip_a && x <= skip_b) {
                i = skip_b - x0;
                continue;
            }
            const float dx = (float)x + .5f - (float)cx;
            const float r = sqrtf(dx * dx + dy * dy);
            if (r < r_in) continue;
            uint16_t c;
            if (r >= (float)rim_out) c = c_out;
            else if (r < (float)LIQ_R) c = c_edge;  // 缝：液体按 2×2 画，圆边上可能没盖到
            else {
                // 玻璃边：贴着窗口亮一点，往外过渡到 paper，再到更暗的外沿
                const float u = (r - (float)LIQ_R) / (float)(rim_out - LIQ_R);
                const uint32_t rgb = u < .22f ? liq_mix(edge, paper, u / .22f) : liq_mix(paper, outer, (u - .22f) / .78f);
                c = liq_rgb565(rgb, swap);
            }
            row[i] = c;
        }
    }
}

void liq_tri_rect(uint16_t *dst, int stride, int x0, int y0, int w, int h, float tx, float ty, float rc, float ang,
                  float soft, uint32_t top, uint32_t bot, int opa, bool swap) {
    if (opa <= 0) return;
    if (opa > 255) opa = 255;
    if (soft < .5f) soft = .5f;
    const float c = cosf(ang), s = sinf(ang);
    // 三个顶点（尖朝下），转好、挪到 (tx, ty)
    const float lx[3] = {0, -rc * .8660254f, rc * .8660254f}, ly[3] = {rc, -rc / 2, -rc / 2};
    float vx[3], vy[3];
    for (int i = 0; i < 3; i++) vx[i] = tx + lx[i] * c - ly[i] * s, vy[i] = ty + lx[i] * s + ly[i] * c;
    // 三条边：朝里的单位法线 n 和 n·P；到边的距离 d = n·X − k，在里面为正
    float nx[3], ny[3], nk[3];
    for (int e = 0; e < 3; e++) {
        const int a = e, b = (e + 1) % 3, o = (e + 2) % 3;
        float px = vy[b] - vy[a], py = -(vx[b] - vx[a]);
        const float len = sqrtf(px * px + py * py);
        px /= len, py /= len;
        if ((vx[o] - vx[a]) * px + (vy[o] - vy[a]) * py < 0) px = -px, py = -py;
        nx[e] = px, ny[e] = py, nk[e] = px * vx[a] + py * vy[a];
    }
    // 脸上的渐变：沿三角自己的「往下」，从上边（−rc/2）到尖（rc），32 档
    uint16_t ramp[32];
    for (int i = 0; i < 32; i++) ramp[i] = liq_rgb565(liq_mix(top, bot, (float)i / 31.f), false);
    const float gx = -s, gy = c, g0 = (tx - s * (-rc / 2)) * gx + (ty + c * (-rc / 2)) * gy, g_inv = 31.f / (1.5f * rc);
    // 只看三角外接圆（加上糊边）和矩形重叠的那块
    const float reach = rc + soft;
    int xa = (int)floorf(tx - reach), xb = (int)ceilf(tx + reach), ya = (int)floorf(ty - reach), yb = (int)ceilf(ty + reach);
    if (xa < x0) xa = x0;
    if (ya < y0) ya = y0;
    if (xb > x0 + w) xb = x0 + w;
    if (yb > y0 + h) yb = y0 + h;
    const float inv_soft = 1.f / soft, half = soft * .5f;
    for (int y = ya; y < yb; y++) {
        const float py = (float)y + .5f;
        uint16_t *row = dst + (y - y0) * stride - x0;
        // 这一行里三条边都还没到「完全透明」的那一段：每条边给一个半平面，求交，只扫这一段
        float lo = (float)xa, hi = (float)xb;
        for (int e = 0; e < 3 && lo < hi; e++) {
            const float rhs = nk[e] - half - ny[e] * py;  // nx·px > rhs
            if (nx[e] > 1e-6f) {
                const float b = rhs / nx[e] - .5f;
                if (b > lo) lo = b;
            } else if (nx[e] < -1e-6f) {
                const float b = rhs / nx[e] - .5f + 1.f;
                if (b < hi) hi = b;
            } else if (rhs >= 0) {
                lo = hi;
            }
        }
        if (lo >= hi) continue;
        const int sa = (int)floorf(lo) < xa ? xa : (int)floorf(lo), sb = (int)ceilf(hi) > xb ? xb : (int)ceilf(hi);
        for (int x = sa; x < sb; x++) {
            const float px = (float)x + .5f;
            float d = nx[0] * px + ny[0] * py - nk[0];
            const float d1 = nx[1] * px + ny[1] * py - nk[1], d2 = nx[2] * px + ny[2] * py - nk[2];
            if (d1 < d) d = d1;
            if (d2 < d) d = d2;
            if (d <= -half) continue;
            const float al = d >= half ? 1.f : d * inv_soft + .5f;
            const int k = (int)(al * (float)opa + .5f);
            if (!k) continue;
            int gi = (int)((px * gx + py * gy - g0) * g_inv);
            gi = gi < 0 ? 0 : gi > 31 ? 31 : gi;
            const uint16_t sc = ramp[gi];
            if (k >= 255) {
                row[x] = swap ? (uint16_t)((sc >> 8) | (sc << 8)) : sc;
                continue;
            }
            const uint16_t dc = swap ? (uint16_t)((row[x] >> 8) | (row[x] << 8)) : row[x];
            const int r = ((sc >> 11) * k + (dc >> 11) * (255 - k) + 127) / 255;
            const int g = (((sc >> 5) & 63) * k + ((dc >> 5) & 63) * (255 - k) + 127) / 255;
            const int b = ((sc & 31) * k + (dc & 31) * (255 - k) + 127) / 255;
            const uint16_t cc = (uint16_t)((r << 11) | (g << 5) | b);
            row[x] = swap ? (uint16_t)((cc >> 8) | (cc << 8)) : cc;
        }
    }
}
