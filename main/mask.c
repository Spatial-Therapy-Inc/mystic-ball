#include "mask.h"

#include <math.h>
#include <string.h>

void mask_rotate(const mask_t *src, float ang, mask_t *dst) {
    // dst 里每个像素：反着转回 src 里去取
    const float c = cosf(ang), s = sinf(ang);
    const float scx = (float)src->w / 2, scy = (float)src->h / 2, dcx = (float)dst->w / 2, dcy = (float)dst->h / 2;
    for (int y = 0; y < dst->h; y++) {
        const float py = (float)y + .5f - dcy;
        uint8_t *row = dst->a + y * dst->w;
        for (int x = 0; x < dst->w; x++) {
            const float px = (float)x + .5f - dcx;
            // 顺时针转 ang 的逆：逆时针转回去（y 朝下的屏幕坐标）
            const float sx = px * c + py * s + scx - .5f, sy = -px * s + py * c + scy - .5f;
            const int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
            const float fx = sx - (float)x0, fy = sy - (float)y0;
            float acc = 0;
            for (int k = 0; k < 4; k++) {
                const int xx = x0 + (k & 1), yy = y0 + (k >> 1);
                if (xx < 0 || yy < 0 || xx >= src->w || yy >= src->h) continue;
                const float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                acc += wgt * (float)src->a[yy * src->w + xx];
            }
            row[x] = (uint8_t)(acc + .5f);
        }
    }
}

void mask_blur(const mask_t *src, mask_t *dst, int radius, uint16_t *tmp) {
    const int w = src->w, h = src->h;
    if (dst->a != src->a) memcpy(dst->a, src->a, (size_t)w * h);
    if (radius <= 0) return;
    const int div = 2 * radius + 1;
    for (int pass = 0; pass < 3; pass++) {
        // 横着：dst → tmp（放大 16 倍存，少丢精度）
        for (int y = 0; y < h; y++) {
            const uint8_t *s = dst->a + y * w;
            uint16_t *t = tmp + y * w;
            int acc = 0;
            for (int x = -radius; x <= radius; x++) acc += s[x < 0 ? 0 : x >= w ? w - 1 : x];
            for (int x = 0; x < w; x++) {
                t[x] = (uint16_t)((acc * 16 + div / 2) / div);
                const int xi = x + radius + 1, xo = x - radius;
                acc += s[xi >= w ? w - 1 : xi] - s[xo < 0 ? 0 : xo];
            }
        }
        // 竖着：tmp → dst
        for (int x = 0; x < w; x++) {
            int acc = 0;
            for (int y = -radius; y <= radius; y++) acc += tmp[(y < 0 ? 0 : y >= h ? h - 1 : y) * w + x];
            for (int y = 0; y < h; y++) {
                dst->a[y * w + x] = (uint8_t)((acc + div * 8) / (div * 16));
                const int yi = y + radius + 1, yo = y - radius;
                acc += tmp[(yi >= h ? h - 1 : yi) * w + x] - tmp[(yo < 0 ? 0 : yo) * w + x];
            }
        }
    }
}

void mask_blend(uint16_t *dst, int stride, int x0, int y0, int w, int h, const mask_t *a, const mask_t *b, float f,
                int mx, int my, uint32_t rgb, int opa, bool swap) {
    if (opa <= 0 || !a) return;
    if (opa > 255) opa = 255;
    const int fb = b ? (int)(f * 256.f + .5f) : 0, fa = 256 - fb;
    const uint16_t sc = (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
    const int xa = mx > x0 ? mx : x0, xb = mx + a->w < x0 + w ? mx + a->w : x0 + w;
    const int ya = my > y0 ? my : y0, yb = my + a->h < y0 + h ? my + a->h : y0 + h;
    for (int y = ya; y < yb; y++) {
        const uint8_t *ra = a->a + (long)(y - my) * a->w, *rb = b ? b->a + (long)(y - my) * b->w : 0;
        uint16_t *row = dst + (long)(y - y0) * stride;
        for (int x = xa; x < xb; x++) {
            const int i = x - mx;
            const int m = b ? (ra[i] * fa + rb[i] * fb) >> 8 : ra[i];
            if (!m) continue;
            const int k = (m * opa * 257 + 32768) >> 16;  // m·opa/255
            if (!k) continue;
            uint16_t d = row[x - x0];
            if (swap) d = (uint16_t)((d >> 8) | (d << 8));
            const int r = ((sc >> 11) * k + (d >> 11) * (255 - k) + 127) / 255;
            const int g = (((sc >> 5) & 63) * k + ((d >> 5) & 63) * (255 - k) + 127) / 255;
            const int bl = ((sc & 31) * k + (d & 31) * (255 - k) + 127) / 255;
            d = (uint16_t)((r << 11) | (g << 5) | bl);
            row[x - x0] = swap ? (uint16_t)((d >> 8) | (d << 8)) : d;
        }
    }
}

bool mask_bbox(const mask_t *m, int *bx, int *by, int *bw, int *bh) {
    int x0 = m->w, y0 = m->h, x1 = -1, y1 = -1;
    for (int y = 0; y < m->h; y++) {
        const uint8_t *row = m->a + (long)y * m->w;
        for (int x = 0; x < m->w; x++) {
            if (!row[x]) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            y1 = y;
        }
    }
    if (x1 < 0) return false;
    *bx = x0, *by = y0, *bw = x1 - x0 + 1, *bh = y1 - y0 + 1;
    return true;
}

void mask_crop(mask_t *m, int x, int y, int w, int h) {
    for (int j = 0; j < h; j++) memmove(m->a + (long)j * w, m->a + (long)(y + j) * m->w + x, (size_t)w);
    m->w = w, m->h = h;
}
