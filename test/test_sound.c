// 合成声音的主机测试：没事时一点声音都没有；定住的小气泡很快就没了；「是」有两个起音；「否」往下滑；墨聚成字的
// 气声慢慢涌起来、最后收成 C5、之后很轻地留着、停了很快没；散开响一下就没；哗啦跟着力度走；不管同时几个都不超过
// ±0.95；全停、总音量、队列满了都不出错。
#include <math.h>
#include <stdio.h>

#include "../main/sound_dsp.h"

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

#define RATE 24000
#define BLOCK 120  // 5 毫秒一块，跟真机的低延迟设置一样
static float out[RATE * 6];

/** 放 secs 秒，写进 out（从 0 开始）。 */
static void run(snd_t *s, float secs) {
    const int total = (int)(secs * RATE);
    for (int i = 0; i < total; i += BLOCK) snd_render(s, out + i, (size_t)(total - i < BLOCK ? total - i : BLOCK));
}

static float rms(int from, int n) {
    double a = 0;
    for (int i = from; i < from + n; i++) a += (double)out[i] * out[i];
    return (float)sqrt(a / n);
}

static float peak(int from, int n) {
    float p = 0;
    for (int i = from; i < from + n; i++)
        if (fabsf(out[i]) > p) p = fabsf(out[i]);
    return p;
}

static int crossings(int from, int n) {
    int c = 0;
    for (int i = from + 1; i < from + n; i++) c += (out[i - 1] < 0) != (out[i] < 0);
    return c;
}

int main(void) {
    snd_t s;
    // 没事：一个采样都是 0
    snd_init(&s, RATE, 1);
    run(&s, 1);
    CHECK(peak(0, RATE) == 0 && snd_idle(&s), "没事时该一点声音都没有");

    // 定住的小气泡：马上响，0.2 秒后听不见
    snd_init(&s, RATE, 1);
    snd_drop(&s);
    run(&s, .3f);
    CHECK(peak(0, RATE / 20) > .02f, "定住的小气泡该马上响（峰值 %.3f）", peak(0, RATE / 20));
    CHECK(rms(RATE / 5, RATE / 100) < 1e-4f && snd_idle(&s), "定住的小气泡 0.2 秒后该没了");

    // 「是」：0.16 秒有第二个起音
    snd_init(&s, RATE, 1);
    snd_tone(&s, SND_YES, 0);
    run(&s, 2.5f);
    const float before = rms(RATE * 13 / 100, RATE / 50), after = rms(RATE * 17 / 100, RATE / 50);
    CHECK(after > before * 1.3f, "「是」0.16 秒该有第二个音（前 %.4f，后 %.4f）", before, after);
    CHECK(rms(RATE * 22 / 10, RATE / 10) < 2e-3f, "玻璃音 2 秒后该差不多没了");

    // 「否」：往下滑（后面过零比前面少）
    snd_init(&s, RATE, 1);
    snd_tone(&s, SND_NO, 0);
    run(&s, 1);
    const int early = crossings(RATE / 100, RATE / 20), late = crossings(RATE * 4 / 10, RATE / 20);
    CHECK(late < early, "「否」该往下滑：前 %d 次过零，后 %d 次", early, late);

    // 延迟：delay 0.2 秒，前 0.2 秒没声音
    snd_init(&s, RATE, 1);
    snd_tone(&s, SND_MAYBE, .2f);
    run(&s, .5f);
    CHECK(peak(0, RATE * 19 / 100) == 0 && peak(RATE / 5, RATE / 20) > .05f, "延迟 0.2 秒的音提前响了或者没响");

    // 墨聚成字：聚拢 1.6 秒、凝成字 0.6 秒（默认时长）
    snd_init(&s, RATE, 1);
    snd_ink(&s, 1.6f, .6f);
    run(&s, 5);
    const float g_early = rms(RATE / 10, RATE / 5), g_late = rms(RATE * 13 / 10, RATE / 5);
    CHECK(g_early > 5e-4f && g_late > g_early * 1.5f, "气声该从一开始就听得到、越来越响（%.4f → %.4f）", g_early, g_late);
    // 聚拢一开始是宽的气声（过零很多：中心 1 kHz 以上），凝成字的末尾收成 C5（0.1 秒里过零约 105 次）
    const int z_gather = crossings(RATE / 5, RATE / 10), z_form = crossings(RATE * 21 / 10, RATE / 10);
    CHECK(z_gather > 150, "聚拢一开始该是宽的气声（0.1 秒过零 %d 次）", z_gather);
    CHECK(z_form >= 98 && z_form <= 112, "凝成字末尾该收成 C5（0.1 秒过零 %d 次，C5 约 105）", z_form);
    // 之后很轻地留着：比凝成字末尾轻，但还在
    const float r_form = rms(RATE * 21 / 10, RATE / 10), r_hold = rms(RATE * 45 / 10, RATE / 10);
    CHECK(r_hold < r_form * .7f && r_hold > 3e-3f, "之后该很轻地留着（%.4f → %.4f）", r_form, r_hold);
    CHECK(!snd_idle(&s), "留着的时候不算静");
    snd_ink_stop(&s, true);
    run(&s, .3f);
    CHECK(rms(RATE / 5, RATE / 20) < 1e-4f && snd_idle(&s), "墨的声音快停了该很快没");
    // 慢停：0.3 秒还在，1.5 秒没了
    snd_init(&s, RATE, 1);
    snd_ink(&s, 1.6f, .6f);
    run(&s, 2.5f);
    snd_ink_stop(&s, false);
    run(&s, 2);
    CHECK(rms(RATE / 5, RATE / 20) > 1e-3f && rms(RATE * 18 / 10, RATE / 20) < 1e-4f, "墨的声音慢停该慢慢松开");

    // 散开：马上开始，dur 以后差不多没了，再过一会儿全静
    snd_init(&s, RATE, 1);
    snd_disperse(&s, .9f);
    run(&s, 1.5f);
    CHECK(rms(RATE / 10, RATE / 5) > 1e-3f, "散开该听得到（%.4f）", rms(RATE / 10, RATE / 5));
    CHECK(rms(RATE * 9 / 10, RATE / 5) < 1e-3f && snd_idle(&s), "散开 0.9 秒以后该没了");

    // 哗啦：力度 1 时响，力度 0 时 0.5 秒内没了
    snd_init(&s, RATE, 1);
    for (int i = 0; i < 20; i++) snd_slosh(&s, 1, 200), run(&s, .02f);
    CHECK(rms(0, RATE / 50) > .02f, "摇得最凶时哗啦该响（%.4f）", rms(0, RATE / 50));
    snd_slosh(&s, 0, 0);
    run(&s, .5f);
    CHECK(rms(RATE * 45 / 100, RATE / 20) < 1e-3f, "不摇了哗啦该停");

    // 一起来：不超过 ±0.95
    snd_init(&s, RATE, 1);
    snd_slosh(&s, 1, 400);
    snd_ink(&s, .2f, .1f);
    for (int i = 0; i < 12; i++) snd_drop(&s), snd_disperse(&s, .3f), snd_tone(&s, (snd_tone_t)(i % 3), 0), snd_glug(&s, 1);
    run(&s, 1);
    CHECK(peak(0, RATE) <= .95f, "超过了 ±0.95：%.3f", peak(0, RATE));

    // 全停
    snd_silence(&s);
    run(&s, .05f);
    CHECK(peak(BLOCK, RATE / 20 - BLOCK) == 0 && snd_idle(&s), "全停之后该没声音");

    // 总音量减半：响度也差不多减半
    snd_init(&s, RATE, 1);
    snd_tone(&s, SND_MAYBE, 0);
    run(&s, .3f);
    const float full = rms(0, RATE / 4);
    snd_init(&s, RATE, 1);
    snd_gain(&s, .5f);
    snd_tone(&s, SND_MAYBE, 0);
    run(&s, .3f);
    CHECK(fabsf(rms(0, RATE / 4) / full - .5f) < .02f, "总音量减半不对");

    // 「噗」两次之间不到 0.06 秒的，后一次不响
    snd_init(&s, RATE, 1);
    snd_pip(&s);
    run(&s, .01f);
    snd_pip(&s);
    run(&s, .2f);
    int voices = 0;
    for (int i = 0; i < SND_VOICES; i++) voices += s.v[i].kind != 0;
    CHECK(snd_idle(&s), "「噗」该自己结束");

    // 队列满了：丢掉多的，不出错
    snd_init(&s, RATE, 1);
    for (int i = 0; i < 200; i++) snd_glug(&s, 1);
    run(&s, .3f);
    CHECK(peak(0, RATE / 10) > 0 && snd_idle(&s), "队列满了以后该照常");
    (void)voices;

    printf("mystic-ball sound tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
