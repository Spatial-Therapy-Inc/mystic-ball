#include "slosh.h"

#include <math.h>

#define TWO_PI_F 6.2831853f

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float minf(float a, float b) { return a < b ? a : b; }

void slosh_config_default(slosh_config_t *c) {
    // 原型（mystic-ball-design/prototype.html）里的默认值
    *c = (slosh_config_t){.period = .8f, .damping = .35f, .couple = .35f, .px_per_g = 25000.f, .max_disp = 42.f,
                          .clear_time = 1.6f, .murk_max = .6f};
}

void slosh_init(slosh_t *s) { *s = (slosh_t){.murk = .06f}; }

void slosh_step(slosh_t *s, const slosh_config_t *c, float ax, float ay, float dt) {
    if (!(dt > 0)) return;
    if (dt > .25f) dt = .25f;  // 卡了很久（息屏回来）就当只过了 0.25 秒
    const float k = (TWO_PI_F / c->period) * (TWO_PI_F / c->period), cd = 2 * c->damping * sqrtf(k);
    const float fx = -ax * c->px_per_g * c->couple, fy = -ay * c->px_per_g * c->couple;
    const int n = (int)ceilf(dt / .004f);
    const float h = dt / (float)n;
    for (int i = 0; i < n; i++) {
        s->vx += (fx - k * s->dx - cd * s->vx) * h;
        s->vy += (fy - k * s->dy - cd * s->vy) * h;
        s->dx += s->vx * h;
        s->dy += s->vy * h;
    }
    // 液体在球里，偏不了太远：到边上就停住往外的那份速度
    const float r = sqrtf(s->dx * s->dx + s->dy * s->dy);
    if (r > c->max_disp) {
        const float ux = s->dx / r, uy = s->dy / r, out = s->vx * ux + s->vy * uy;
        s->dx = ux * c->max_disp, s->dy = uy * c->max_disp;
        if (out > 0) s->vx -= out * ux, s->vy -= out * uy;
    }
    // 摇得多凶：最近 0.25 秒的加速度，和液体本身流得多快
    const float a2 = ax * ax + ay * ay;
    s->rms += (a2 - s->rms) * minf(1, dt / .25f);
    const float speed = sqrtf(s->vx * s->vx + s->vy * s->vy);
    float e = clamp01((sqrtf(s->rms) - .2f) / 1.3f);
    const float es = s->hush > 0 ? 0 : clamp01(speed / 260.f) * .7f;
    if (s->hush > 0) s->hush -= dt;
    if (es > e) e = es;
    if (s->churn > 0) {
        if (e < .55f) e = .55f;
        s->churn -= dt;
    }
    s->energy += (e - s->energy) * minf(1, dt / (e > s->energy ? .06f : .3f));
    // 浑得快，清得慢：clear_time 秒里清掉九成五
    const float target = clamp01(.06f + s->energy * 1.15f);
    const float tau = target > s->murk ? .12f : (c->clear_time / 3 > .1f ? c->clear_time / 3 : .1f);
    s->murk += (target - s->murk) * minf(1, dt / tau);
}

void slosh_kick(slosh_t *s, float vx, float vy) {
    s->vx += vx, s->vy += vy;
    s->murk = minf(1, s->murk + .12f);
}

float slosh_amp(const slosh_t *s, const slosh_config_t *c) { return .06f + s->murk * c->murk_max; }
