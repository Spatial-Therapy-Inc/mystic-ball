// 墨聚成字时间线的主机测试：起点看不见、一路上连贯不跳、字只会越来越清、只定住一次、转的方向不回头、
// 结束时归位；在屏上时呼吸、慢慢转；散开时松开、淡掉，淡完了才归零；被打断时接着来。
#include <math.h>
#include <stdio.h>

#include "../main/ink.h"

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

#define NEAR(a, b, e) (fabsf((a) - (b)) <= (e))

int main(void) {
    ink_times_t tm;
    ink_times_default(&tm);
    CHECK(NEAR(ink_total(&tm), 1.79f, 1e-4f), "默认一共 1.79 秒，实际 %.3f", ink_total(&tm));

    // 一开始偏离中心 26–58 像素；两个方向都有
    int cw = 0, ccw = 0;
    for (uint32_t seed = 1; seed < 200; seed++) {
        ink_t r;
        ink_init(&r, &tm, seed * 2654435761u, 0, 0, 0);
        const float off = hypotf(r.p0x, r.p0y);
        CHECK(off >= 26.f - 1e-3f && off <= 58.f + 1e-3f, "种子 %u 偏了 %.1f", (unsigned)seed, off);
        cw += r.dir > 0, ccw += r.dir < 0;
    }
    CHECK(cw > 50 && ccw > 50, "转的方向该两边都有（顺 %d、逆 %d）", cw, ccw);

    ink_t r;
    ink_init(&r, &tm, 42, 0, 0, 0);
    ink_pose_t p;
    ink_at(&r, 0, -1, &p);
    CHECK(p.phase == INK_GATHER && p.a == 0 && p.text_a == 0 && p.blur == 3 && NEAR(p.depth, 1, 1e-5f) &&
              p.pull == 0 && p.swirl == 0,
          "一开始液体里什么都还没有");
    CHECK(NEAR(p.x, r.p0x, 1e-4f) && NEAR(p.y, r.p0y, 1e-4f), "一开始偏在一边");

    // 聚拢一开始就看得出：过了三成，那团墨已经有最浓时的四成以上
    ink_at(&r, tm.gather * .3f, 0, &p);
    CHECK(p.a > .46f * .4f, "聚拢三成时墨还太淡（%.3f）", p.a);

    // 每 1 毫秒走一步
    float prev_t = -1;
    ink_pose_t q;
    ink_at(&r, 0, -1, &q);
    int sets = 0, blurrier = 0, fainter = 0, back = 0, deeper = 0;
    float jump_mix = 0, jump_a = 0, jump_xy = 0, jump_sw = 0, jump_pull = 0, jump_sig = 0, jump_text = 0;
    for (int i = 0; i <= 4000; i++) {
        const float t = (float)i / 1000.f;
        ink_at(&r, t, prev_t, &p);
        if (i) {
            blurrier += p.blur > q.blur + 1e-6f;
            fainter += p.text_a < q.text_a - 1e-6f;
            back += (p.swirl - q.swirl) * r.dir < -1e-6f;
            deeper += p.depth > q.depth + 1e-6f;
            jump_a = fmaxf(jump_a, fabsf(p.a - q.a));
            jump_mix = fmaxf(jump_mix, fabsf(p.mix - q.mix));
            jump_xy = fmaxf(jump_xy, hypotf(p.x - q.x, p.y - q.y));
            jump_sw = fmaxf(jump_sw, fabsf(p.swirl - q.swirl));
            jump_pull = fmaxf(jump_pull, fabsf(p.pull - q.pull));
            jump_sig = fmaxf(jump_sig, fabsf(p.sig - q.sig));
            jump_text = fmaxf(jump_text, fabsf(p.text_a - q.text_a));
        }
        sets += p.set;
        q = p, prev_t = t;
    }
    CHECK(sets == 1, "定住报了 %d 次", sets);
    CHECK(blurrier == 0 && fainter == 0, "字该只会越来越清（变糊 %d 步、变淡 %d 步）", blurrier, fainter);
    CHECK(back == 0, "转的方向回头了 %d 步", back);
    CHECK(deeper == 0, "有 %d 步往深处退了", deeper);
    CHECK(jump_mix < .01f, "纹理露出多少跳了 %.4f", jump_mix);
    CHECK(jump_a < .01f && jump_xy < .5f && jump_sw < .01f && jump_pull < .01f && jump_sig < .5f && jump_text < .01f,
          "有一步跳了：浓 %.4f、位置 %.3f、转 %.4f、收 %.4f、大小 %.3f、字 %.4f", jump_a, jump_xy, jump_sw, jump_pull,
          jump_sig, jump_text);

    // 聚浓的前两成半里字还完全看不见，过了一半就隐约看得到；凝成字过了三成，字还很糊
    ink_at(&r, tm.gather + tm.thicken * .2f, 0, &p);
    CHECK(p.phase == INK_THICKEN && p.text_a == 0, "聚浓前两成半就有字了（%.3f）", p.text_a);
    ink_at(&r, tm.gather + tm.thicken * .6f, 0, &p);
    CHECK(p.text_a > .03f, "聚浓过了六成字的轮廓还看不到（%.3f）", p.text_a);
    ink_at(&r, tm.gather + tm.thicken + tm.form * .3f, 0, &p);
    CHECK(p.phase == INK_FORM && p.blur > 1.5f, "凝成字三成时就清楚了（模糊 %.2f）", p.blur);
    // 凝成字时那团墨退成一圈柔光：比聚浓最浓时淡、比聚浓最紧时大
    ink_at(&r, ink_total(&tm) + 1, ink_total(&tm) + .99f, &p);
    CHECK(p.phase == INK_DONE && p.text_a == 1 && p.blur == 0 && p.depth == 0 && p.x == 0 && p.y == 0 && !p.set,
          "结束时字该正正地清楚地在中间");
    CHECK(p.a < .46f && p.a > .1f && p.sig > 80.f, "结束时墨该退成一圈柔光（浓 %.2f、大小 %.0f）", p.a, p.sig);

    // 上一次散到一半被打断：接着来，不跳，接着往原来那边转；聚拢完纹理全露出来
    for (uint32_t seed = 1; seed < 20; seed++) {
        ink_t r2;
        ink_init(&r2, &tm, seed * 2654435761u, -1.5f, .3f, .4f);
        ink_at(&r2, 0, -1, &p);
        CHECK(NEAR(p.swirl, -1.5f, 1e-5f) && NEAR(p.pull, .3f, 1e-5f) && NEAR(p.mix, .4f, 1e-5f) && r2.dir < 0,
              "接着上一次的转、收、露出多少（%.2f、%.2f、%.2f，方向 %.0f）", p.swirl, p.pull, p.mix, r2.dir);
        ink_at(&r2, tm.gather, 0, &p);
        CHECK(NEAR(p.mix, 1, 1e-5f), "聚拢完纹理该全露出来（%.2f）", p.mix);
    }

    // 在屏上：呼吸在 0.17 上下一成以内，慢慢接着转，转到 6 为止
    ink_at(&r, ink_total(&tm) + 1, ink_total(&tm) + .99f, &p);
    float lo = 1, hi = 0;
    const float sw_start = p.swirl;
    for (int i = 0; i < 2000; i++) {
        ink_hold(&p, r.dir, (float)i * .01f, .01f);
        lo = fminf(lo, p.a), hi = fmaxf(hi, p.a);
    }
    CHECK(lo >= .17f * .9f - 1e-4f && hi <= .17f * 1.1f + 1e-4f && hi - lo > .02f, "呼吸不对：%.3f..%.3f", lo, hi);
    CHECK((p.swirl - sw_start) * r.dir > 2.f && fabsf(p.swirl) <= 6.01f, "在屏上该慢慢接着转（%.2f → %.2f）", sw_start,
          p.swirl);

    // 散开：u = 0 原样，u = 1 字和墨都没了、收松开了；一路上墨只会淡、收只会松、接着往同一边转
    ink_pose_t from = p, s;
    ink_disperse(&from, r.dir, 0, &s);
    CHECK(s.text_a == from.text_a && s.a == from.a && s.pull == from.pull && s.swirl == from.swirl,
          "散开的第一帧该和原来一样");
    ink_disperse(&from, r.dir, 1, &s);
    CHECK(s.phase == INK_DONE && s.text_a == 0 && s.a == 0 && s.pull == 0 && s.swirl == 0 && s.mix == 0 &&
              NEAR(s.blur, 3, 1e-5f) && NEAR(s.depth, 1, 1e-5f),
          "散完该什么都归零：字 %.2f 墨 %.2f 收 %.2f 转 %.2f 露出 %.2f", s.text_a, s.a, s.pull, s.swirl, s.mix);
    // 散的过程中：墨只会淡、收只会松、接着往同一边转、纹理只会淡回去；往外流比淡回去早（过了三成，收已经松了一半，
    // 纹理还露出一大半）
    float la = from.a, lp = from.pull, ls = from.swirl, lm = from.mix;
    int bad = 0;
    for (int i = 1; i < 100; i++) {
        ink_disperse(&from, r.dir, (float)i / 100.f, &s);
        bad += s.a > la + 1e-6f || s.pull > lp + 1e-6f || (s.swirl - ls) * r.dir < -1e-6f || s.mix > lm + 1e-6f;
        la = s.a, lp = s.pull, ls = s.swirl, lm = s.mix;
    }
    CHECK(bad == 0, "散开时有 %d 步墨变浓、收变紧、倒着转或者纹理又露出来", bad);
    ink_disperse(&from, r.dir, .3f, &s);
    CHECK(s.pull < from.pull * .5f && s.mix > .7f, "该先往外流再淡回去（收 %.2f、露出 %.2f）", s.pull, s.mix);
    // 最后一步之前纹理已经差不多淡没了：转、收归零看不出来
    ink_disperse(&from, r.dir, .99f, &s);
    CHECK(s.mix < .001f, "散完前一步纹理还露出 %.4f，归零会跳", s.mix);

    printf("mystic-ball ink tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
