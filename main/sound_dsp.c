#include "sound_dsp.h"

#include <math.h>
#include <string.h>

#define TWO_PI_F 6.2831853f

enum { C_SLOSH = 1, C_INK, C_INK_STOP, C_DROP, C_DISPERSE, C_TONE, C_PIP, C_GLUG, C_SILENCE, C_GAIN };

// ---------------------------------------------------------------- 命令队列（单写单读）

static void post(snd_t *s, uint8_t type, float a, float b) {
    const uint32_t h = s->head;
    if (h - s->tail >= SND_QUEUE) return;  // 满了就丢：下一帧还会再发
    s->q[h % SND_QUEUE] = (snd_cmd_t){type, a, b};
    __sync_synchronize();
    s->head = h + 1;
}

void snd_slosh(snd_t *s, float energy, float speed) { post(s, C_SLOSH, energy, speed); }
void snd_ink(snd_t *s, float gather, float form) { post(s, C_INK, gather, form); }
void snd_ink_stop(snd_t *s, bool fast) { post(s, C_INK_STOP, fast ? 1.f : 0.f, 0); }
void snd_drop(snd_t *s) { post(s, C_DROP, 0, 0); }
void snd_disperse(snd_t *s, float dur) { post(s, C_DISPERSE, dur, 0); }
void snd_tone(snd_t *s, snd_tone_t tone, float delay) { post(s, C_TONE, (float)tone, delay); }
void snd_pip(snd_t *s) { post(s, C_PIP, 0, 0); }
void snd_glug(snd_t *s, float strength) { post(s, C_GLUG, strength, 0); }
void snd_silence(snd_t *s) { post(s, C_SILENCE, 0, 0); }
void snd_gain(snd_t *s, float master) { post(s, C_GAIN, master, 0); }

// ---------------------------------------------------------------- 小工具

static uint32_t next(snd_t *s) {
    uint32_t x = s->rng;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return s->rng = x;
}
static float noise(snd_t *s) { return (float)(int32_t)next(s) * (1.f / 2147483648.f); }
static float rnd(snd_t *s, float lo, float hi) { return lo + (hi - lo) * (float)(next(s) >> 8) / 16777216.f; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/** RBJ 带通（峰值 0 dB）或高通。只改系数，不动状态，扫频时不咔哒。 */
static void bq_set(snd_biquad_t *f, float fc, float q, float rate, bool highpass) {
    fc = clampf(fc, 30.f, rate * .45f);
    const float w0 = TWO_PI_F * fc / rate, cw = cosf(w0), alpha = sinf(w0) / (2 * q), a0 = 1 + alpha;
    if (highpass) {
        f->b0 = (1 + cw) / 2 / a0, f->b1 = -(1 + cw) / a0, f->b2 = (1 + cw) / 2 / a0;
    } else {
        f->b0 = alpha / a0, f->b1 = 0, f->b2 = -alpha / a0;
    }
    f->a1 = -2 * cw / a0, f->a2 = (1 - alpha) / a0;
}

static inline float bq_run(snd_biquad_t *f, float x) {
    const float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

static snd_voice_t *voice(snd_t *s) {
    for (int i = 0; i < SND_VOICES; i++)
        if (!s->v[i].kind) return &s->v[i];
    return NULL;
}

/** 一个声部：kind，频率 f0 → f1 用 glide 秒（指数），att 秒升到 peak，dur 秒里衰减到听不见，delay 秒以后开始。 */
static void start_att(snd_t *s, int kind, float f0, float f1, float glide, float peak, float dur, float q, float delay,
                      float att) {
    snd_voice_t *v = voice(s);
    if (!v || peak <= 0 || dur <= att + .002f) return;
    *v = (snd_voice_t){.kind = kind, .t = -delay, .f = f0, .f1 = f1, .glide = glide, .peak = peak, .dur = dur, .q = q,
                       .att = att};
    v->ratio = glide > 0 && f0 > 0 ? powf(f1 / f0, s->dt / glide) : 1.f;
    v->k = logf(peak / 1e-4f) / (dur - att);
    if (kind != 1) bq_set(&v->bq, f0, q, (float)s->rate, kind == 3);
}

static void start(snd_t *s, int kind, float f0, float f1, float glide, float peak, float dur, float q, float delay) {
    start_att(s, kind, f0, f1, glide, peak, dur, q, delay, .008f);
}

/** 一个小气泡：很短、音高往上扬（水里的气泡缩小、浮到水面时就是这样），低的多、高的少。 */
static void bubble(snd_t *s, float amp) {
    const float u = rnd(s, 0, 1), f0 = 380.f + 920.f * u * u;
    const float dur = rnd(s, .018f, .06f);
    start_att(s, 1, f0, f0 * rnd(s, 1.25f, 1.9f), dur, rnd(s, .03f, .11f) * amp, dur, 0, 0, .002f);
}

static void bell(snd_t *s, float f, float delay, float glide) {
    static const float part[3][3] = {{1.f, .16f, 1.6f}, {2.76f, .045f, .7f}, {5.4f, .018f, .35f}};
    for (int i = 0; i < 3; i++) {
        const float fp = f * part[i][0];
        start(s, 1, fp, fp * glide, glide != 1.f ? .45f : 0, part[i][1], part[i][2], 0, delay);
    }
}

static void apply(snd_t *s, const snd_cmd_t *c) {
    switch (c->type) {
    case C_SLOSH: {
        // 冒泡的密度和响度跟着力度；底下一层很轻的水声，音色跟着流速
        const float speed = clampf(c->b / 240.f, 0, 1), e = clampf(c->a > speed * .6f ? c->a : speed * .6f, 0, 1);
        s->bubble_rate = e > .02f ? 70.f * powf(e, 1.2f) : 0;
        s->bubble_amp = .4f + .6f * e;
        s->slosh_target = .12f * powf(e, 1.4f);
        s->slosh_fc = 300.f + 900.f * speed;
        break;
    }
    case C_INK:
        s->ink_on = true, s->ink_t = 0, s->ink_lfo = 0;
        s->ink_g = c->a > .2f ? c->a : .2f, s->ink_f = c->b > .1f ? c->b : .1f;
        break;
    case C_INK_STOP:
        s->ink_on = false;
        s->ink_release = expf(-s->dt / (c->a > .5f ? .03f : .3f));
        break;
    case C_DROP:  // 定住：一个小气泡（铃音另外发）
        start_att(s, 1, 900.f, 1500.f, .05f, .05f, .05f, 0, 0, .002f);
        break;
    case C_DISPERSE: {  // 一口往外散、越来越亮的气声，带几个四散的小气泡
        const float d = clampf(c->a, .3f, 2.4f);
        start_att(s, 2, 650.f, 2600.f, d * .8f, .09f, d, 1.4f, 0, d * .25f < .08f ? d * .25f : .08f);
        const int nb = 3 + (int)(next(s) % 3);
        for (int i = 0; i < nb; i++) {
            const float f0 = rnd(s, 700.f, 1400.f), du = rnd(s, .025f, .05f);
            start_att(s, 1, f0, f0 * rnd(s, 1.3f, 1.8f), du, rnd(s, .025f, .05f), du, 0, rnd(s, 0, d * .6f), .002f);
        }
        break;
    }
    case C_TONE:
        if ((int)c->a == SND_YES) bell(s, 659.25f, c->b, 1.f), bell(s, 987.77f, c->b + .16f, 1.f);
        else if ((int)c->a == SND_MAYBE) bell(s, 880.f, c->b, 1.f);
        else bell(s, 880.f, c->b, .84f);
        break;
    case C_PIP:
        if (s->pip_gap >= .06f) s->pip_gap = 0, start(s, 1, 1800.f, 2700.f, .03f, .035f, .06f, 0, 0);
        break;
    case C_GLUG: {  // 一个大一点的气泡「咕」
        const float f0 = rnd(s, 260.f, 420.f);
        start_att(s, 1, f0, f0 * rnd(s, 1.6f, 2.2f), .07f, .2f * clampf(c->a, 0, 1), .09f, 0, 0, .004f);
        break;
    }
    case C_SILENCE:
        for (int i = 0; i < SND_VOICES; i++) s->v[i].kind = 0;
        s->ink_on = false, s->ink_ng = s->ink_tg = 0;
        s->slosh_target = 0, s->slosh_gain = 0, s->bubble_rate = 0;
        break;
    case C_GAIN:
        s->master = clampf(c->a, 0, 1);
        break;
    }
}

// ---------------------------------------------------------------- 初始化、放音

void snd_init(snd_t *s, uint32_t rate, uint32_t seed) {
    memset(s, 0, sizeof(*s));
    s->rate = rate ? rate : 24000;
    s->dt = 1.f / (float)s->rate;
    s->rng = seed ? seed : 0x9E3779B9u;
    s->master = 1;
    s->slosh_fc = 600;
    s->slosh_smooth = 1.f - expf(-s->dt / .05f);
    s->ink_smooth = 1.f - expf(-s->dt / .03f);
    s->ink_release = expf(-s->dt / .3f);
    s->pip_gap = 1;
    bq_set(&s->slosh_bq, 600, .9f, (float)s->rate, false);
    bq_set(&s->ink_bq, 1500, .8f, (float)s->rate, false);
}

static float ease_in_out(float t) { return t < .5f ? 2 * t * t : 1 - (-2 * t + 2) * (-2 * t + 2) / 2; }

/** 墨那一层，每块算一次：聚拢、聚浓那段带通从 1500 Hz、很宽（Q 0.8）收到 700 Hz、Q 3，频率跟着一个越转越快的旋
 *  （1.2 → 3 Hz，±14%）晃；凝成字那段收到 C5、Q 45，气声淡下去、正弦升上来；之后只留很轻的一点那个音。
 *  气声按要的响度（均方根）换算增益：带通越窄，同样的增益越小声。 */
static void ink_block(snd_t *s, float block) {
    if (!s->ink_on) return;
    const float t = s->ink_t, G = s->ink_g, F = s->ink_f, rate = (float)s->rate;
    float fc, q, rms, tone, depth, lr;
    if (t < G) {
        const float u = t / G, e = ease_in_out(u);
        fc = 1500.f * powf(700.f / 1500.f, e), q = .8f * powf(3.f / .8f, e);
        // 一开始就听得到（画面上墨一开始就在动），后面接着涌：前面快、后面再往上推一把
        rms = .012f * (.55f * (1 - (1 - u) * (1 - u) * (1 - u)) + .45f * u * u), tone = 0, depth = .14f, lr = 1.2f + 1.8f * u;
    } else if (t < G + F) {
        const float u = (t - G) / F, eo = 1 - (1 - u) * (1 - u) * (1 - u);
        fc = 700.f * powf(523.25f / 700.f, eo), q = 3.f * powf(15.f, powf(u, 1.2f));
        rms = .012f * powf(1 - u, 1.5f), tone = .03f * u * u, depth = .14f * (1 - u) * (1 - u), lr = 3;
    } else {
        fc = 523.25f, q = 45, rms = 0, tone = .012f + .018f * expf(-(t - G - F) / 1.2f), depth = 0, lr = 3;
    }
    s->ink_lfo += TWO_PI_F * lr * block;
    if (s->ink_lfo > TWO_PI_F) s->ink_lfo -= TWO_PI_F;
    const float f = fc * (1 + depth * sinf(s->ink_lfo));
    bq_set(&s->ink_bq, f, q, rate, false);
    s->ink_ng_t = rms / (.577f * sqrtf(1.57f * (f / q) / (rate / 2)));
    s->ink_tg_t = tone;
}

void snd_render(snd_t *s, float *out, size_t n) {
    // 1. 收命令
    while (s->tail != s->head) {
        __sync_synchronize();
        const snd_cmd_t c = s->q[s->tail % SND_QUEUE];
        s->tail++;
        apply(s, &c);
    }
    const float rate = (float)s->rate, block = (float)n * s->dt;
    // 2. 这一块的滤波器：哗啦的音色、泛音气声的扫频、带通声部的扫频
    bq_set(&s->slosh_bq, s->slosh_fc, .9f, rate, false);
    ink_block(s, block);
    for (int i = 0; i < SND_VOICES; i++) {
        snd_voice_t *v = &s->v[i];
        if (v->kind == 2 && v->t >= 0) bq_set(&v->bq, v->f, v->q, rate, false);
    }
    s->pip_gap += block;
    // 这一块里冒几个气泡声（平均每秒 bubble_rate 个）
    for (float p = s->bubble_rate * block; p > 0; p -= 1.f)
        if (p >= 1.f || rnd(s, 0, 1) < p) bubble(s, s->bubble_amp);
    // 3. 一个个采样
    for (size_t k = 0; k < n; k++) {
        const float nz = noise(s);
        float y = 0;
        // 哗啦
        s->slosh_gain += (s->slosh_target - s->slosh_gain) * s->slosh_smooth;
        if (s->slosh_gain > 1e-5f) y += bq_run(&s->slosh_bq, nz) * s->slosh_gain;
        // 墨那一层：气声收窄成 C5，正弦（C5 + G5，3.2 Hz 揉音）从里面升上来
        if (s->ink_on) {
            s->ink_ng += (s->ink_ng_t - s->ink_ng) * s->ink_smooth;
            s->ink_tg += (s->ink_tg_t - s->ink_tg) * s->ink_smooth;
            s->ink_t += s->dt;
        } else {
            s->ink_ng *= s->ink_release, s->ink_tg *= s->ink_release;
        }
        if (s->ink_ng > 1e-6f || s->ink_tg > 1e-6f) {
            const float vib = 3.f * sinf(TWO_PI_F * 3.2f * s->ink_t);
            s->ink_p1 += TWO_PI_F * (523.25f + vib) * s->dt;
            s->ink_p2 += TWO_PI_F * (783.99f + vib * 1.5f) * s->dt;
            if (s->ink_p1 > TWO_PI_F) s->ink_p1 -= TWO_PI_F;
            if (s->ink_p2 > TWO_PI_F) s->ink_p2 -= TWO_PI_F;
            y += bq_run(&s->ink_bq, nz) * s->ink_ng + s->ink_tg * (.8f * sinf(s->ink_p1) + .4f * sinf(s->ink_p2));
        }
        // 一次性的声部
        for (int i = 0; i < SND_VOICES; i++) {
            snd_voice_t *v = &s->v[i];
            if (!v->kind) continue;
            if (v->t < 0) {
                v->t += s->dt;
                continue;
            }
            const float a = v->t < v->att ? v->peak * v->t / v->att : v->peak * expf(-v->k * (v->t - v->att));
            if (v->kind == 1) {
                v->phase += TWO_PI_F * v->f * s->dt;
                if (v->phase > TWO_PI_F) v->phase -= TWO_PI_F;
                y += a * sinf(v->phase);
            } else {
                y += a * bq_run(&v->bq, nz);
            }
            if (v->t < v->glide) v->f *= v->ratio;
            v->t += s->dt;
            if (v->t >= v->dur) v->kind = 0;
        }
        y *= s->master;
        out[k] = y > .95f ? .95f : y < -.95f ? -.95f : y;
    }
}

bool snd_idle(const snd_t *s) {
    if (s->head != s->tail || s->ink_on || s->ink_ng > 1e-4f || s->ink_tg > 1e-4f || s->slosh_gain > 1e-4f ||
        s->slosh_target > 0 || s->bubble_rate > 0)
        return false;
    for (int i = 0; i < SND_VOICES; i++)
        if (s->v[i].kind) return false;
    return true;
}
