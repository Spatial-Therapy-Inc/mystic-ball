#include "motes.h"

#include <math.h>

#define TWO_PI_F 6.2831853f

static uint32_t next(uint32_t *s) {
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x;
}
static float rnd(uint32_t *s) { return (float)(next(s) >> 8) / 16777216.f; }
static float lerp(float a, float b, float t) { return a + (b - a) * t; }

static void place(motes_t *m, mote_t *p, float fade) {
    const float a = TWO_PI_F * rnd(&m->rng), r = sqrtf(rnd(&m->rng)) * m->window;
    *p = (mote_t){.x = cosf(a) * r, .y = sinf(a) * r, .z = rnd(&m->rng), .fade = fade};
}

void motes_init(motes_t *m, int n, float window, uint32_t seed) {
    *m = (motes_t){.n = n < 0 ? 0 : n > MOTES_MAX ? MOTES_MAX : n, .window = window, .rng = seed ? seed : 1u};
    m->idle_bubble = 5.f + 4.f * rnd(&m->rng);
    for (int i = 0; i < m->n; i++) place(m, &m->m[i], 1);
}

void motes_bubble(motes_t *m, float x, float y, float r) {
    for (int i = 0; i < BUBBLES_MAX; i++) {
        if (m->b[i].alive) continue;
        m->b[i] = (bubble_t){.x = x, .y = y, .z = 1, .r = r, .t = 0, .w = TWO_PI_F * rnd(&m->rng),
                             .sp = .32f + .28f * rnd(&m->rng), .alive = true};
        return;
    }
}

static void bubble_anywhere(motes_t *m, bool flat, float upx, float upy) {
    const float a = TWO_PI_F * rnd(&m->rng), r = sqrtf(rnd(&m->rng)) * (m->window - 14.f);
    float x = cosf(a) * r, y = sinf(a) * r;
    if (!flat) {  // 竖着拿：从下半边冒，往上漂
        const float along = x * upx + y * upy;
        if (along > 0) x -= 2 * along * upx, y -= 2 * along * upy;
    }
    motes_bubble(m, x, y, 2.f + 2.6f * rnd(&m->rng));
}

int motes_step(motes_t *m, float dt, float energy, float dx, float dy, bool stirring, bool quiet, bool flat, float upx,
               float upy) {
    if (!(dt > 0)) return 0;
    if (dt > .1f) dt = .1f;
    // 颗粒：慢慢乱漂，摇的时候被搅起来；走出窗口就从别处淡入
    const float damp = 1.f - 1.6f * dt > 0 ? 1.f - 1.6f * dt : 0;
    for (int i = 0; i < m->n; i++) {
        mote_t *p = &m->m[i];
        p->vx += (rnd(&m->rng) - .5f) * (26.f + energy * 700.f) * dt;
        p->vy += (rnd(&m->rng) - .5f) * (26.f + energy * 700.f) * dt;
        p->vx *= damp, p->vy *= damp;
        p->x += p->vx * dt, p->y += p->vy * dt;
        p->fade = p->fade + dt * .7f > 1 ? 1 : p->fade + dt * .7f;
        const float par = lerp(1.25f, .7f, p->z);
        const float ex = p->x + dx * par, ey = p->y + dy * par;
        if (ex * ex + ey * ey > (m->window + 10.f) * (m->window + 10.f)) place(m, p, 0);
    }
    // 冒泡：摇着时多冒，空着时隔几秒冒一个；扣着、息屏时不冒
    if (!quiet) {
        if (stirring) {
            m->bubble_acc += dt * (2.f + energy * 7.f);
            while (m->bubble_acc > 1) m->bubble_acc -= 1, bubble_anywhere(m, flat, upx, upy);
        } else if ((m->idle_bubble -= dt) <= 0) {
            m->idle_bubble = 6.f + 5.f * rnd(&m->rng);
            bubble_anywhere(m, flat, upx, upy);
        }
    }
    // 气泡：竖着往上漂、左右轻轻摆；平放朝人浮上来
    int popped = 0;
    for (int i = 0; i < BUBBLES_MAX; i++) {
        bubble_t *b = &m->b[i];
        if (!b->alive) continue;
        b->t += dt;
        if (flat) {
            b->z -= dt * b->sp;
            b->x += sinf(b->t * 2.4f + b->w) * 5.f * dt;
        } else {
            const float v = 16.f + b->r * 7.f, side = sinf(b->t * 3.f + b->w) * 9.f;
            b->x += (upx * v - upy * side) * dt, b->y += (upy * v + upx * side) * dt;
            b->z = .4f;
        }
        const float ex = b->x + dx * .95f, ey = b->y + dy * .95f;
        if (b->z <= 0 || ex * ex + ey * ey > (m->window + 7.f) * (m->window + 7.f) || b->t > 12.f) {
            b->alive = false;
            for (int k = 0; k < BUBBLES_MAX; k++)
                if (!m->p[k].alive) {
                    m->p[k] = (pop_t){.x = b->x, .y = b->y, .r = flat ? b->r : b->r, .t = 0, .alive = true};
                    break;
                }
            popped++;
        }
    }
    for (int k = 0; k < BUBBLES_MAX; k++)
        if (m->p[k].alive && (m->p[k].t += dt) >= .2f) m->p[k].alive = false;
    return popped;
}

// ---------------------------------------------------------------- 画

static inline uint16_t blend565(uint16_t dst, uint16_t src, int k, bool swap) {
    if (k <= 0) return dst;
    if (swap) dst = (uint16_t)((dst >> 8) | (dst << 8));
    uint16_t c = src;
    if (k < 255) {
        const int r = ((src >> 11) * k + (dst >> 11) * (255 - k) + 127) / 255;
        const int g = (((src >> 5) & 63) * k + ((dst >> 5) & 63) * (255 - k) + 127) / 255;
        const int b = ((src & 31) * k + (dst & 31) * (255 - k) + 127) / 255;
        c = (uint16_t)((r << 11) | (g << 5) | b);
    }
    return swap ? (uint16_t)((c >> 8) | (c << 8)) : c;
}

static inline uint16_t to565(uint32_t rgb) {
    return (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
}

/** 一个圆点（软边）：中心 (px, py)（整帧坐标），半径 rad 以内透明度按 shape 从 a 落到 0。 */
static void dot(uint16_t *dst, int stride, int x0, int y0, int w, int h, float px, float py, float rad, float a,
                bool soft, uint16_t col, bool swap, float ccx, float ccy, float clip2) {
    if (a <= .003f || rad <= 0) return;
    int xa = (int)floorf(px - rad), xb = (int)ceilf(px + rad), ya = (int)floorf(py - rad), yb = (int)ceilf(py + rad);
    if (xa < x0) xa = x0;
    if (ya < y0) ya = y0;
    if (xb > x0 + w) xb = x0 + w;
    if (yb > y0 + h) yb = y0 + h;
    const float inv = 1.f / rad;
    for (int y = ya; y < yb; y++) {
        uint16_t *row = dst + (long)(y - y0) * stride - x0;
        const float ddy = (float)y + .5f - py, cyy = ((float)y + .5f - ccy) * ((float)y + .5f - ccy);
        for (int x = xa; x < xb; x++) {
            const float ddx = (float)x + .5f - px, d = sqrtf(ddx * ddx + ddy * ddy) * inv;
            if (d >= 1) continue;
            const float cxx = (float)x + .5f - ccx;
            if (cxx * cxx + cyy > clip2) continue;
            const float s = soft ? (1 - d) * (1 - d) : (d > .7f ? (1 - d) / .3f : 1);
            row[x] = blend565(row[x], col, (int)(a * s * 255.f + .5f), swap);
        }
    }
}

void motes_draw(const motes_t *m, uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, float dx,
                float dy, float zmin, float zmax, float murk, uint32_t cream, bool swap, float clip) {
    const float clip2 = clip * clip;
    const uint16_t col = to565(cream);
    for (int i = 0; i < m->n; i++) {
        const mote_t *p = &m->m[i];
        if (p->z < zmin || p->z >= zmax) continue;
        const float par = lerp(1.25f, .7f, p->z);
        const float r = lerp(3.1f, .8f, powf(p->z, .7f));
        const float a = lerp(.34f, .09f, p->z) * p->fade * (1 - murk * .55f * p->z);
        const bool soft = r > 1.8f;  // 近的失焦：大而糊
        dot(dst, stride, x0, y0, w, h, (float)cx + p->x + dx * par, (float)cy + p->y + dy * par, soft ? r * 1.7f : r + .5f,
            a, soft, col, swap, (float)cx, (float)cy, clip2);
    }
}

void bubbles_draw(const motes_t *m, uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, float dx,
                  float dy, bool flat, uint32_t cream, bool swap, float clip) {
    const float clip2 = clip * clip;
    const uint16_t col = to565(cream);
    for (int i = 0; i < BUBBLES_MAX; i++) {
        const bubble_t *b = &m->b[i];
        if (!b->alive) continue;
        const float rr = flat ? b->r * (.35f + .65f * (1 - b->z)) : b->r, a = flat ? .12f + .5f * (1 - b->z) : .45f;
        const float bx = (float)cx + b->x + dx * .95f, by = (float)cy + b->y + dy * .95f;
        // 一圈细边、很淡的里子
        int xa = (int)floorf(bx - rr - 1), xb = (int)ceilf(bx + rr + 1), ya = (int)floorf(by - rr - 1),
            yb = (int)ceilf(by + rr + 1);
        if (xa < x0) xa = x0;
        if (ya < y0) ya = y0;
        if (xb > x0 + w) xb = x0 + w;
        if (yb > y0 + h) yb = y0 + h;
        for (int y = ya; y < yb; y++) {
            uint16_t *row = dst + (long)(y - y0) * stride - x0;
            const float ddy = (float)y + .5f - by, cyy = ((float)y + .5f - (float)cy) * ((float)y + .5f - (float)cy);
            for (int x = xa; x < xb; x++) {
                const float cxx = (float)x + .5f - (float)cx;
                if (cxx * cxx + cyy > clip2) continue;
                const float ddx = (float)x + .5f - bx, d = sqrtf(ddx * ddx + ddy * ddy), e = fabsf(d - rr);
                float k = e < 1.f ? (1 - e) * .8f : 0;
                if (d < rr) k += .06f;
                if (k > 0) row[x] = blend565(row[x], col, (int)(a * k * 255.f + .5f), swap);
            }
        }
        // 左上一点高光
        const float hr = rr * .22f > .6f ? rr * .22f : .6f;
        dot(dst, stride, x0, y0, w, h, bx - rr * .35f, by - rr * .35f, hr + .5f, a * 1.1f > 1 ? 1 : a * 1.1f, false, col,
            swap, (float)cx, (float)cy, clip2);
    }
    for (int k = 0; k < BUBBLES_MAX; k++) {
        const pop_t *p = &m->p[k];
        if (!p->alive) continue;
        const float u = p->t / .2f, rr = p->r + u * 7.f, a = (1 - u) * .5f;
        const float bx = (float)cx + p->x + dx * .95f, by = (float)cy + p->y + dy * .95f;
        int xa = (int)floorf(bx - rr - 1), xb = (int)ceilf(bx + rr + 1), ya = (int)floorf(by - rr - 1),
            yb = (int)ceilf(by + rr + 1);
        if (xa < x0) xa = x0;
        if (ya < y0) ya = y0;
        if (xb > x0 + w) xb = x0 + w;
        if (yb > y0 + h) yb = y0 + h;
        for (int y = ya; y < yb; y++) {
            uint16_t *row = dst + (long)(y - y0) * stride - x0;
            const float ddy = (float)y + .5f - by, cyy = ((float)y + .5f - (float)cy) * ((float)y + .5f - (float)cy);
            for (int x = xa; x < xb; x++) {
                const float cxx = (float)x + .5f - (float)cx;
                if (cxx * cxx + cyy > clip2) continue;
                const float ddx = (float)x + .5f - bx, e = fabsf(sqrtf(ddx * ddx + ddy * ddy) - rr);
                if (e < 1.f) row[x] = blend565(row[x], col, (int)(a * (1 - e) * 255.f + .5f), swap);
            }
        }
    }
}
