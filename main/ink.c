#include "ink.h"

#include <math.h>

#define PI_F 3.14159265f

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float lerp(float a, float b, float t) { return a + (b - a) * t; }
static float ease_in_out(float t) { return t < .5f ? 2 * t * t : 1 - (-2 * t + 2) * (-2 * t + 2) / 2; }
static float ease_out(float t) { return 1 - (1 - t) * (1 - t) * (1 - t); }
static float ease_in(float t) { return t * t; }

// 2026-12-01 真机上试墨聚成字，嫌字出来慢：0.7 / 0.9 / 0.6 缩到 0.5 / 0.6 / 0.45，停手到读出答案 2 秒左右
void ink_times_default(ink_times_t *tm) { *tm = (ink_times_t){.gather = .5f, .thicken = .6f, .form = .45f, .set = .24f}; }

float ink_total(const ink_times_t *tm) { return tm->gather + tm->thicken + tm->form + tm->set; }

static uint32_t next(uint32_t *s) {
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x;
}

static float rand01(uint32_t *s) { return (float)(next(s) >> 8) / 16777216.f; }

void ink_init(ink_t *r, const ink_times_t *tm, uint32_t rnd, float swirl0, float pull0, float mix0) {
    uint32_t s = rnd;
    r->tm = *tm;
    r->dir = (next(&s) & 1) ? 1.f : -1.f;
    if (mix0 > .01f && fabsf(swirl0) > .05f) r->dir = swirl0 > 0 ? 1.f : -1.f;  // 还在转着：接着往那边转
    const float a = 2 * PI_F * rand01(&s), d = 26.f + 32.f * rand01(&s);  // 偏离中心 26–58 像素
    r->p0x = cosf(a) * d, r->p0y = sinf(a) * d;
    const float b = 2 * PI_F * rand01(&s);
    r->dvx = cosf(b) * 9.f, r->dvy = sinf(b) * 9.f;
    r->sw0 = swirl0, r->pu0 = pull0, r->mi0 = mix0;
}

void ink_at(const ink_t *r, float t, float prev_t, ink_pose_t *o) {
    const float d1 = r->tm.gather, d2 = r->tm.thicken, d3 = r->tm.form, d4 = r->tm.set;
    const float c0 = d1 + d2 + d3;  // 定住那一刻
    const float ex = r->p0x + r->dvx, ey = r->p0y + r->dvy;
    *o = (ink_pose_t){0};
    o->set = prev_t < c0 && t >= c0;
    if (t < 0) t = 0;
    if (t < d1) {
        // 聚拢：偏在一边的地方，墨从四周往里流、慢慢打旋，中间亮起一团；一开始就看得出在动（这段只有 0.7 秒）
        const float u = d1 > 0 ? t / d1 : 1, e = ease_in_out(u), eo = ease_out(u);
        o->phase = INK_GATHER;
        o->a = .34f * eo;
        o->sig = lerp(175, 125, e);
        o->pull = lerp(r->pu0, .45f, e);
        o->swirl = r->sw0 + r->dir * 1.1f * e;
        o->mix = lerp(r->mi0, 1, e);
        o->x = r->p0x + r->dvx * u, o->y = r->p0y + r->dvy * u;
        o->blur = 3;
        o->depth = lerp(1, .72f, e);
    } else if (t < d1 + d2) {
        // 聚浓：越收越紧、越转越快，漂到正中；过了两成半，那团亮里就隐约有了字的轮廓（最糊那档，淡淡的）
        const float u = (t - d1) / d2, e = ease_in_out(u), eo = ease_out(u);
        o->phase = INK_THICKEN;
        o->a = lerp(.34f, .46f, e);
        o->sig = lerp(125, 80, e);
        o->pull = lerp(.45f, .95f, eo);
        o->swirl = r->sw0 + r->dir * lerp(1.1f, 2.6f, eo);
        o->mix = 1;
        o->x = lerp(ex, 0, eo), o->y = lerp(ey, 0, eo);
        o->text_a = .3f * ease_in(clamp01((u - .25f) / .75f));
        o->blur = 3;
        o->depth = lerp(.72f, .2f, e);
    } else if (t < c0) {
        // 凝成字：字从那团里由糊变清，那团亮退成字后面一圈柔光
        const float u = (t - d1 - d2) / d3, eo = ease_out(u);
        o->phase = INK_FORM;
        o->a = lerp(.46f, .17f, ease_in_out(u));
        o->sig = lerp(80, 118, eo);
        o->pull = .95f;
        o->swirl = r->sw0 + r->dir * lerp(2.6f, 3.f, eo);
        o->mix = 1;
        o->text_a = lerp(.3f, 1, clamp01(u / .45f));
        o->blur = 3 * (1 - ease_in_out(powf(u, 1.25f)));
        o->depth = lerp(.2f, 0, u);
    } else {
        o->phase = t < c0 + d4 ? INK_SET : INK_DONE;
        o->a = .17f, o->sig = 118, o->pull = .95f, o->swirl = r->sw0 + r->dir * 3.f, o->mix = 1;
        o->text_a = 1;
    }
}

void ink_hold(ink_pose_t *p, float dir, float t, float dt) {
    p->a = .17f * (1 + .1f * sinf(t * 2 * PI_F / 3.4f));
    if (fabsf(p->swirl) < 6.f) p->swirl += dir * .12f * dt;
    p->set = false;
}

void ink_disperse(const ink_pose_t *from, float dir, float u, ink_pose_t *o) {
    u = clamp01(u);
    const float e = ease_out(u);
    *o = *from;
    o->set = false;
    o->text_a = from->text_a * (1 - e);
    o->blur = lerp(from->blur, 3, e);
    o->a = from->a * (1 - ease_in_out(u));
    o->sig = lerp(from->sig, 200, e);
    o->pull = from->pull * (1 - e);
    o->swirl = from->swirl + dir * 1.2f * e;
    o->mix = from->mix * (1 - ease_in_out(u));  // 往外流先看得出来，再淡回平常的液体
    o->depth = lerp(from->depth, 1, ease_in(u));
    if (u >= 1) o->phase = INK_DONE, o->a = 0, o->text_a = 0, o->pull = 0, o->swirl = 0, o->mix = 0;
}
