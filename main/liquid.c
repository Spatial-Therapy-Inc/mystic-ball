#include "liquid.h"

#include <math.h>
#include <string.h>

// 热循环放不放 IRAM：摸底量过，放进 IRAM 单核反而从 24.5 毫秒慢到 28.4（取数和取指令抢内部 RAM），两个核一起算
// 也没变快。所以不放，留着这个记号以后再试。
#define LIQ_HOT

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
static inline __attribute__((always_inline)) float samp(const uint8_t *n, float u, float v) {
    const int x0 = (int)u, y0 = (int)v;
    const float fx = u - (float)x0, fy = v - (float)y0;
    const int xa = x0 & (LIQ_NOISE - 1), xb = (x0 + 1) & (LIQ_NOISE - 1);
    const int ya = (y0 & (LIQ_NOISE - 1)) * LIQ_NOISE, yb = ((y0 + 1) & (LIQ_NOISE - 1)) * LIQ_NOISE;
    const float a = n[ya + xa], b = n[ya + xb], c = n[yb + xa], d = n[yb + xb];
    return (a + (b - a) * fx + (c - a + (a - b + d - c) * fx) * fy) * (1.f / 255.f);
}

void liq_render(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride, int cx,
                int cy) {
    liq_render_rect(noise, lut, f, dst, stride, 0, 0, 1 << 29, 1 << 29, cx, cy);
}

LIQ_HOT void liq_render_rect(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst,
                             int stride, int x0, int y0, int w, int h, int cx, int cy) {
    const int x1 = x0 + w, y1 = y0 + h;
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
        const int hx_max = (int)sqrtf(hh), n_blocks = 2 * hx_max;
        // 这一行的块从整帧的 xl 起，每块 2 像素；只算和矩形 [x0, x1) 有交的那些块
        const int xl = cx - 2 * hx_max;
        int i0 = 0, i1 = n_blocks;
        if (xl < x0) i0 = (x0 - xl) / 2;
        if (xl + 2 * n_blocks > x1) i1 = (x1 - xl + 1) / 2;
        if (i0 >= i1) continue;
        float X = (float)(-2 * hx_max + 1 + 2 * i0);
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
        // 两行在 dst 里的起点（下标按整帧的 x 算，所以可能是负数），和这一行在不在矩形里
        const bool in0 = ra >= y0 && ra < y1, in1 = rb >= y0 && rb < y1;
        const long base0 = (long)(ra - y0) * stride - x0, base1 = (long)(rb - y0) * stride - x0;
        int px = xl + 2 * i0;
        for (int i = i0; i < i1; i++, px += 2, X += 2, u1 += du1, u2 += du2, v2 += dv2) {
            const float n = samp(noise, u1, v1) * .62f + samp(noise, u2, v2) * .38f;
            float v = baseY + .42f * (1.f - (X * X + Y * Y) * inv_r2) + amp * (n - .5f);
            if (f->glow > 0) {
                const float ex = X - f->gx, g = 1.f - (ex * ex + eyy) * g_inv;
                if (g > 0) v += f->glow * g * g;
            }
            const int k = (int)(v * 255.f);
            const uint16_t c = lut[k < 0 ? 0 : k > 255 ? 255 : k];
            const bool left = px >= x0, right = px + 1 < x1;  // 块骑在矩形边上时只写里面那个像素
            if (in0) {
                if (left) dst[base0 + px] = c;
                if (right) dst[base0 + px + 1] = c;
            }
            if (in1) {
                if (left) dst[base1 + px] = c;
                if (right) dst[base1 + px + 1] = c;
            }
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

void liq_ink_prepare(liq_ink_t *k, float x, float y, float a, float sig, float pull, float swirl, float mix) {
    // 格点离窗口圆心最远 LIQ_R + 2·LIQ_GRID，墨的中心偏离圆心不超过 110（一开始偏 58、漂 9，加上液体晃）
    const float dmax = (float)(LIQ_R + 2 * LIQ_GRID) + 110.f, bin = dmax * dmax / (float)LIQ_INK_N;
    const float p_inv = 1.f / (185.f * 185.f), g_inv = 1.f / (sig > 1.f ? sig * sig : 1.f);
    k->x = x, k->y = y, k->a = a, k->mix = mix < 0 ? 0 : mix > 1 ? 1 : mix, k->inv_bin = 1.f / bin;
    for (int i = 0; i <= LIQ_INK_N; i++) {
        const float d2 = (float)i * bin, w = expf(-d2 * p_inv), sc = 1.f + pull * w, th = swirl * w;
        k->c[i] = cosf(th) * sc, k->s[i] = sinf(th) * sc;
        k->g[i] = expf(-d2 * g_inv);
    }
}

LIQ_HOT void liq_render_smooth(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst,
                               int stride, int x0, int y0, int w, int h, int cx, int cy, uint8_t *grid) {
    const int G = LIQ_GRID, R = LIQ_R;
    // 格点从圆的外接方块左上角往外一格起，每 G 像素一个
    const int gx0 = cx - R - G, gy0 = cy - R - G;
    // 矩形和圆的外接方块求交
    const int rx0 = x0 > cx - R ? x0 : cx - R, rx1 = x0 + w < cx + R ? x0 + w : cx + R;
    const int ry0 = y0 > cy - R ? y0 : cy - R, ry1 = y0 + h < cy + R ? y0 + h : cy + R;
    if (rx0 >= rx1 || ry0 >= ry1) return;
    const int i0 = (rx0 - gx0) / G, i1 = (rx1 - 1 - gx0) / G + 1;
    const int j0 = (ry0 - gy0) / G, j1 = (ry1 - 1 - gy0) / G + 1;
    const int gw = i1 - i0 + 1;

    // 1. 格点上的值（颜色表的下标）：跟 liq_render_rect 一样的式子，只是每 G×G 像素算一次
    const float s1 = 1.f / 3.4f, s2 = 1.f / 1.7f, s3 = 1.f / 1.15f, ca = cosf(.65f), sa = sinf(.65f), off = 8192.f;
    const float inv_r2 = 1.f / ((float)R * R), inv_r = 1.f / (float)R, g_inv = 1.f / (175.f * 175.f);
    const liq_ink_t *ink = f->ink;
    const float amp = f->amp * 1.6f, d2x = f->dx * 1.4f, d2y = f->dy * 1.4f;
    const float lim2 = (float)(R + 2 * G) * (float)(R + 2 * G);  // 圆边上的像素要用到的格点都在这里面
    for (int j = j0; j <= j1; j++) {
        const float Y = (float)(gy0 + j * G - cy);
        uint8_t *g = grid + (j - j0) * gw;
        const float baseY = .12f - .05f * Y * inv_r, eyy = (Y - f->gy) * (Y - f->gy);
        for (int i = i0; i <= i1; i++) {
            const float X = (float)(gx0 + i * G - cx);
            if (X * X + Y * Y > lim2) {
                g[i - i0] = 0;
                continue;
            }
            // 墨：离墨的中心越近，取纹理的地方越往外、转得越多，看上去纹理往中心流、打着旋（查表插值）
            float sx = X, sy = Y, gk = 0, n3 = .5f;
            if (ink) {
                const float ex = X - ink->x, ey = Y - ink->y;
                float t = (ex * ex + ey * ey) * ink->inv_bin;
                if (t > (float)LIQ_INK_N) t = (float)LIQ_INK_N;
                int b = (int)t;
                if (b >= LIQ_INK_N) b = LIQ_INK_N - 1;
                const float fr = t - (float)b;
                const float c = ink->c[b] + (ink->c[b + 1] - ink->c[b]) * fr, s = ink->s[b] + (ink->s[b + 1] - ink->s[b]) * fr;
                gk = ink->g[b] + (ink->g[b + 1] - ink->g[b]) * fr;
                sx = ink->x + ex * c - ey * s, sy = ink->y + ex * s + ey * c;
                n3 = samp(noise, (sx - f->dx + f->f3x) * s3 + off, (sy - f->dy + f->f3y) * s3 + off);
            }
            float n1 = samp(noise, (sx - f->dx + f->f1x) * s1 + off, (sy - f->dy + f->f1y) * s1 + off);
            const float xr = sx - d2x, yr = sy - d2y;
            float n2 = samp(noise, (xr * ca - yr * sa + f->f2x) * s2 + off, (xr * sa + yr * ca + f->f2y) * s2 + off);
            if (ink && ink->mix < .999f) {
                // 散开的后半段：收过转过的纹理淡回平常的（交叉，不倒着转回去）
                const float m = ink->mix, xu = X - d2x, yu = Y - d2y;
                const float u1 = samp(noise, (X - f->dx + f->f1x) * s1 + off, (Y - f->dy + f->f1y) * s1 + off);
                const float u2 = samp(noise, (xu * ca - yu * sa + f->f2x) * s2 + off, (xu * sa + yu * ca + f->f2y) * s2 + off);
                n1 = u1 + (n1 - u1) * m, n2 = u2 + (n2 - u2) * m;
            }
            float v = baseY + .42f * (1.f - (X * X + Y * Y) * inv_r2) + amp * ((n1 * .62f + n2 * .38f) - .5f);
            // 中间一团带纹理的亮，四周跟着清一点（墨都聚过去了）
            if (ink) v += ink->a * (gk * (.5f + 1.25f * (n3 * .7f + n1 * .3f - .5f)) - .14f * (1.f - gk));
            if (f->glow > 0) {
                const float ex = X - f->gx, gl = 1.f - (ex * ex + eyy) * g_inv;
                if (gl > 0) v += f->glow * gl * gl;
            }
            // 玻璃的内阴影：离边 34 像素以内慢慢压暗，到边上压掉六成（原型里玻璃那一层的径向渐变）
            const float rr2 = X * X + Y * Y;
            if (rr2 > (float)(R - 34) * (float)(R - 34)) {
                const float u = (sqrtf(rr2) - (float)(R - 34)) / 34.f;
                v *= 1.f - .62f * (u > 1 ? 1 : u);
            }
            const int k = (int)(v * 255.f);
            g[i - i0] = (uint8_t)(k < 0 ? 0 : k > 255 ? 255 : k);
        }
    }

    // 2. 像素：圆里的每个像素在四个格点之间双线性插值（整数），再查颜色表。按行算到圆边，不留缝
    for (int y = ry0; y < ry1; y++) {
        const float dy = (float)y + .5f - (float)cy, hh = (float)R * R - dy * dy;
        if (hh <= 0) continue;
        const float hw = sqrtf(hh);
        int xa = (int)ceilf((float)cx - hw - .5f), xb = (int)floorf((float)cx + hw - .5f) + 1;
        if (xa < rx0) xa = rx0;
        if (xb > rx1) xb = rx1;
        if (xa >= xb) continue;
        const int gyr = y - gy0, fy = gyr % G;
        const uint8_t *ga = grid + (gyr / G - j0) * gw, *gb = ga + gw;
        const long base = (long)(y - y0) * stride - x0;
        int x = xa;
        while (x < xb) {
            const int gxr = x - gx0, i = gxr / G - i0;
            int fx = gxr % G;
            const int l = ga[i] * (G - fy) + gb[i] * fy, r = ga[i + 1] * (G - fy) + gb[i + 1] * fy;
            const int end = x + (G - fx) < xb ? x + (G - fx) : xb;
            for (; x < end; x++, fx++) dst[base + x] = lut[(l * (G - fx) + r * fx + G * G / 2) / (G * G)];
        }
    }
}
