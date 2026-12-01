// 液体惯性和浑浊的主机测试：静着不动、晃一下按周期来回再停住、使劲摇也不发散、摇浑了再澄清。
#include <math.h>
#include <stdio.h>

#include "../main/slosh.h"

static int checks, fails;
#define CHECK(c, ...)                                   \
    do {                                                \
        checks++;                                       \
        if (!(c)) {                                     \
            fails++;                                    \
            printf("不过 %s:%d：", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

int main(void) {
    slosh_config_t c;
    slosh_config_default(&c);
    slosh_t s;

    // 没人动：一直不动，浑浊停在最低
    slosh_init(&s);
    for (int i = 0; i < 300; i++) slosh_step(&s, &c, 0, 0, 1.f / 30);
    CHECK(s.dx == 0 && s.dy == 0 && s.energy < 1e-6f, "没人动却动了");
    CHECK(fabsf(s.murk - .06f) < .01f && fabsf(slosh_amp(&s, &c) - (.06f + .06f * c.murk_max)) < .01f, "静着的浑浊不对");

    // 点一下：按周期来回（过零的间隔约半个周期），5 秒内停住
    slosh_init(&s);
    slosh_kick(&s, 150, 0);
    int crossings = 0;
    float first = -1, last = -1, prev = 0, peak = 0;
    for (int i = 1; i <= 5000; i++) {
        slosh_step(&s, &c, 0, 0, .001f);
        const float t = (float)i / 1000.f;
        if (fabsf(s.dx) > peak) peak = fabsf(s.dx);
        if (i > 1 && ((prev < 0) != (s.dx < 0)) && t < 2.5f) {
            crossings++;
            if (first < 0) first = t;
            last = t;
        }
        prev = s.dx;
    }
    const float half = crossings > 1 ? (last - first) / (float)(crossings - 1) : 0;
    // 有阻尼时周期比 period 长一点：0.8 / √(1 − 0.35²) ≈ 0.854 秒
    CHECK(crossings >= 3 && half > .38f && half < .50f, "来回的半个周期 %.3f 秒（%d 次过零）", half, crossings);
    CHECK(peak > 10 && peak < c.max_disp, "点一下晃了 %.1f 像素", peak);
    CHECK(fabsf(s.dx) < .5f && fabsf(s.vx) < 3, "5 秒后该停住：位移 %.2f，速度 %.2f", s.dx, s.vx);

    // 推一下就晚半拍：机身往右加速，液体先往左偏
    slosh_init(&s);
    for (int i = 0; i < 50; i++) slosh_step(&s, &c, .5f, 0, .002f);
    CHECK(s.dx < -1, "机身往右加速，液体该往左偏：%.2f", s.dx);

    // 使劲摇（3 g，4 下每秒，3 秒）：不发散、不超过最大位移，浑起来
    slosh_init(&s);
    float maxr = 0;
    for (int i = 0; i < 3000; i++) {
        const float t = (float)i / 1000.f, a = 3.f * sinf(2 * 3.14159265f * 4 * t);
        slosh_step(&s, &c, a, a * .3f, .001f);
        const float r = hypotf(s.dx, s.dy);
        if (r > maxr) maxr = r;
    }
    CHECK(!isnan(s.dx) && !isnan(s.vx) && maxr <= c.max_disp + 1e-3f, "摇得太凶发散了：最大 %.2f", maxr);
    CHECK(s.energy > .6f && s.murk > .6f, "使劲摇该很浑：力度 %.2f，浑浊 %.2f", s.energy, s.murk);

    // 停手以后：clear_time 的两倍时间里差不多澄清
    for (int i = 0; i < (int)(c.clear_time * 2 * 1000); i++) slosh_step(&s, &c, 0, 0, .001f);
    CHECK(s.murk < .2f, "停手 %.1f 秒还很浑：%.2f", c.clear_time * 2, s.murk);

    // 浑得快：轻摇（1.2 g）0.3 秒就明显浑了
    slosh_init(&s);
    for (int i = 0; i < 300; i++) slosh_step(&s, &c, 1.2f * sinf(2 * 3.14159265f * 4 * (float)i / 1000.f), 0, .001f);
    CHECK(s.murk > .3f, "摇 0.3 秒还不够浑：%.2f", s.murk);

    // 自己翻搅：没人摇也浑起来，翻搅完再澄清
    slosh_init(&s);
    s.churn = .8f;
    for (int i = 0; i < 800; i++) slosh_step(&s, &c, 0, 0, .001f);
    CHECK(s.murk > .4f, "翻搅时该浑：%.2f", s.murk);
    for (int i = 0; i < 4000; i++) slosh_step(&s, &c, 0, 0, .001f);
    CHECK(s.murk < .2f && s.churn <= 0, "翻搅完该澄清：%.2f", s.murk);

    // 卡了一下（dt 很大、或者是 0）：不出错
    slosh_init(&s);
    slosh_kick(&s, 100, -80);
    slosh_step(&s, &c, 0, 0, 5.f);
    slosh_step(&s, &c, 0, 0, 0);
    CHECK(!isnan(s.dx) && hypotf(s.dx, s.dy) <= c.max_disp + 1e-3f, "dt 很大时出错了");

    printf("mystic-ball slosh tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
