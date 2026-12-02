// 玩法的主机测试：答案表、抽法、状态机、提示、结果那句话。
#include <stdio.h>
#include <string.h>

#include "../main/ball.h"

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

static int utf8_chars(const char *s) {
    int n = 0;
    for (; *s; s++) n += ((unsigned char)*s & 0xC0) != 0x80;
    return n;
}

static ball_t fresh(void) {
    ball_config_t c;
    ball_config_default(&c);
    ball_t b;
    ball_init(&b, &c, 12345, -1);
    return b;
}

/** 走到答案在屏上：摇、停、静够、浮好。 */
static void to_shown(ball_t *b) {
    ball_event(b, BALL_EV_SHAKE_START);
    ball_event(b, BALL_EV_SHAKE_END);
    ball_tick(b, 2.f);
    ball_event(b, BALL_EV_RISEN);
}

static void test_launch_reveal(void) {
    // 没有启动记录：等用户摇，不管别的参数是什么
    CHECK(!ball_reveal_on_launch(false, NULL, NULL) && !ball_reveal_on_launch(false, "voice", "now"), "没有启动记录该等用户摇");
    // 参数没说：只有说话打开（voice）出答案；点应用环（home）、装完打开（install）、不认识的、没有 intent 都等用户摇
    CHECK(ball_reveal_on_launch(true, "voice", NULL), "说话打开、没传 reveal，该直接出答案");
    CHECK(!ball_reveal_on_launch(true, "home", NULL), "从应用环点开该等用户摇（真机测试 2026-12-02）");
    CHECK(!ball_reveal_on_launch(true, "install", NULL), "装完打开该等用户摇");
    CHECK(!ball_reveal_on_launch(true, "别的", NULL) && !ball_reveal_on_launch(true, "", NULL) &&
              !ball_reveal_on_launch(true, NULL, NULL),
          "不认识的 intent、没有 intent 都等用户摇");
    // 参数明确说了算，不看 intent
    CHECK(ball_reveal_on_launch(true, "home", "now") && ball_reveal_on_launch(true, "voice", "now"), "传了 now 该出答案");
    CHECK(!ball_reveal_on_launch(true, "voice", "wait") && !ball_reveal_on_launch(true, "home", "wait"), "传了 wait 该等用户摇");
    CHECK(ball_reveal_on_launch(true, "voice", "") && ball_reveal_on_launch(true, "voice", "别的") &&
              !ball_reveal_on_launch(true, "home", "别的"),
          "reveal 不认识的值当没传，看 intent");
    // 说话打开、没带问题：直接翻搅、出答案；带了问题：先显示问题再出
    ball_t b;
    ball_config_t cfg;
    ball_config_default(&cfg);
    ball_init(&b, &cfg, 7, -1);
    ball_out_t o = ball_launch(&b, false, ball_reveal_on_launch(true, "voice", NULL));
    CHECK(b.state == BALL_QUIET && (o.act & BALL_DO_CHURN) && (o.act & BALL_DO_PREPARE), "没带问题、说话打开：该直接翻搅出答案");
    ball_init(&b, &cfg, 7, -1);
    ball_launch(&b, true, ball_reveal_on_launch(true, "voice", NULL));
    CHECK(b.state == BALL_QUESTION && b.reveal_now, "带着问题、说话打开：先显示问题，之后直接出答案");
    ball_init(&b, &cfg, 7, -1);
    ball_launch(&b, false, ball_reveal_on_launch(true, "voice", "wait"));
    CHECK(b.state == BALL_IDLE, "传了 wait：空着等用户摇");
    ball_init(&b, &cfg, 7, -1);
    o = ball_launch(&b, false, ball_reveal_on_launch(true, "home", NULL));
    CHECK(b.state == BALL_IDLE && !(o.act & BALL_DO_PREPARE), "从应用环点开：空着等用户摇，不准备答案");
}

int main(void) {
    test_launch_reveal();
    // 答案表：是 10、说不准 5、否 5；中文不超过 5 个字，英文不超过 30 个字符
    int tone[3] = {0, 0, 0};
    for (int i = 0; i < BALL_ANSWERS; i++) {
        tone[ball_answers[i].tone]++;
        CHECK(utf8_chars(ball_answers[i].zh) <= 5, "第 %d 句中文太长：%s", i, ball_answers[i].zh);
        CHECK(strlen(ball_answers[i].en) <= 30, "第 %d 句英文太长：%s", i, ball_answers[i].en);
    }
    CHECK(tone[BALL_YES] == 10 && tone[BALL_MAYBE] == 5 && tone[BALL_NO] == 5, "比例不对：%d/%d/%d", tone[0], tone[1],
          tone[2]);

    // 抽法：10 万次，每句 5% 左右（± 0.3%），一次都不连着重复
    {
        ball_t b = fresh();
        int count[BALL_ANSWERS] = {0}, repeats = 0, prev = -1;
        for (int i = 0; i < 100000; i++) {
            const int k = ball_pick(&b);
            count[k]++;
            repeats += k == prev;
            prev = k;
        }
        int lo = 100000, hi = 0;
        for (int i = 0; i < BALL_ANSWERS; i++) {
            if (count[i] < lo) lo = count[i];
            if (count[i] > hi) hi = count[i];
        }
        CHECK(lo >= 4700 && hi <= 5300, "抽得不均匀：最少 %d、最多 %d（每句该 5000 左右）", lo, hi);
        CHECK(repeats == 0, "连着重复了 %d 次", repeats);
        ball_t c = fresh();
        c.last = 7;
        for (int i = 0; i < 50; i++) {
            const int before = c.last, k = ball_pick(&c);
            CHECK(k != before, "跟上一次（存下来的）一样了");
        }
    }

    // 摇一次的整个过程
    {
        ball_t b = fresh();
        CHECK(b.state == BALL_IDLE && ball_hint(&b) == 0, "刚打开不该马上出提示");
        ball_tick(&b, .9f);
        CHECK(ball_hint(&b) == 1, "空着 0.9 秒该出「想个问题，摇一摇」");
        CHECK(!ball_keep_screen_on(&b), "空着时不该一直亮屏");
        ball_out_t o = ball_event(&b, BALL_EV_SHAKE_START);
        CHECK(b.state == BALL_STIR && !(o.act & BALL_DO_SINK) && ball_hint(&b) == 0, "摇起来了");
        CHECK(ball_keep_screen_on(&b), "摇着时要亮屏");
        o = ball_event(&b, BALL_EV_SHAKE_END);
        CHECK(b.state == BALL_QUIET && (o.act & BALL_DO_PREPARE), "停手后该静着、答案选好");
        CHECK(b.answer >= 0 && b.answer < BALL_ANSWERS && b.asks == 1, "答案 %d，问了 %d 次", b.answer, b.asks);
        CHECK(b.quiet >= b.cfg.quiet_min && b.quiet <= b.cfg.quiet_max, "静的时长 %.2f 不在 %.1f–%.1f", b.quiet,
              b.cfg.quiet_min, b.cfg.quiet_max);
        o = ball_tick(&b, b.quiet - .01f);
        CHECK(b.state == BALL_QUIET && !o.act, "静够之前不该浮");
        o = ball_tick(&b, .02f);
        CHECK(b.state == BALL_RISE && (o.act & BALL_DO_RISE) && b.showing, "静够了该浮");
        ball_event(&b, BALL_EV_RISEN);
        CHECK(b.state == BALL_SHOWN && !ball_keep_screen_on(&b), "浮好了是答案，照共享的息屏时间走");
        o = ball_tick(&b, 19.f);
        CHECK(b.state == BALL_SHOWN, "20 秒前答案该还在");
        o = ball_tick(&b, 1.5f);
        CHECK(b.state == BALL_SINKING && (o.act & BALL_DO_SINK) && o.sink_s > 2.f, "20 秒没人动该慢慢沉下去");
        ball_event(&b, BALL_EV_SUNK);
        CHECK(b.state == BALL_IDLE && !b.showing, "沉完回到空着");
        ball_tick(&b, 1.f);
        CHECK(ball_hint(&b) == 1, "沉完又该出提示");
    }

    // 浮的时候再摇：答案被搅散、快快散开，重新摇
    {
        ball_t b = fresh();
        ball_event(&b, BALL_EV_SHAKE_START);
        ball_event(&b, BALL_EV_SHAKE_END);
        ball_tick(&b, 2.f);
        const ball_out_t o = ball_event(&b, BALL_EV_SHAKE_START);
        CHECK(b.state == BALL_STIR && (o.act & BALL_DO_SINK) && o.sink_s < .5f, "浮的时候摇：该搅散重来");
    }

    // 点一下：空着时问一次；答案在屏上时沉下去再问；息屏时只亮屏；在浮时不变
    {
        ball_t b = fresh();
        ball_out_t o = ball_event(&b, BALL_EV_TAP);
        CHECK(b.state == BALL_QUIET && (o.act & BALL_DO_PREPARE) && !(o.act & BALL_DO_SINK), "空着点一下该问一次");
        ball_tick(&b, 2.f);
        o = ball_event(&b, BALL_EV_TAP);
        CHECK(b.state == BALL_RISE && !o.act, "在浮时点一下状态不变");
        ball_event(&b, BALL_EV_RISEN);
        const int before = b.answer;
        o = ball_event(&b, BALL_EV_TAP);
        CHECK(b.state == BALL_QUIET && (o.act & BALL_DO_SINK) && (o.act & BALL_DO_PREPARE), "答案在屏上点一下：沉下去再问");
        CHECK(b.answer != before && b.asks == 3 - 1, "换了一句，问了两次（%d）", b.asks);
    }

    // 侧键：答案在屏上→沉下去；空着→息屏；息屏→亮屏；摇着→停下
    {
        ball_t b = fresh();
        to_shown(&b);
        ball_out_t o = ball_event(&b, BALL_EV_KEY);
        CHECK(b.state == BALL_SINKING && (o.act & BALL_DO_SINK) && (o.act & BALL_DO_SILENCE), "答案在屏上按侧键该沉下去");
        ball_event(&b, BALL_EV_SUNK);
        o = ball_event(&b, BALL_EV_KEY);
        CHECK(b.state == BALL_OFF && (o.act & BALL_DO_SCREEN_OFF), "空着按侧键该息屏");
        o = ball_event(&b, BALL_EV_TAP);
        CHECK(b.state == BALL_IDLE && o.act == BALL_DO_SCREEN_ON, "息屏时点屏幕只亮屏，不问");
        ball_event(&b, BALL_EV_KEY);
        o = ball_event(&b, BALL_EV_KEY);
        CHECK(b.state == BALL_IDLE && o.act == BALL_DO_SCREEN_ON, "息屏时按侧键亮屏");
        ball_event(&b, BALL_EV_SHAKE_START);
        o = ball_event(&b, BALL_EV_KEY);
        CHECK(b.state == BALL_IDLE && (o.act & BALL_DO_SILENCE), "摇着按侧键该停下");
        ball_event(&b, BALL_EV_KEY);
        o = ball_event(&b, BALL_EV_SHAKE_START);
        CHECK(b.state == BALL_STIR && (o.act & BALL_DO_SCREEN_ON), "息屏时摇该亮屏并开始问");
    }

    // 扣下再翻回来
    {
        ball_t b = fresh();
        ball_event(&b, BALL_EV_SHAKE_START);
        ball_event(&b, BALL_EV_SHAKE_END);
        ball_tick(&b, 2.f);
        ball_out_t o = ball_event(&b, BALL_EV_FACE_DOWN);
        CHECK(b.state == BALL_DARK && !b.showing && (o.act & BALL_DO_CLEAR) && (o.act & BALL_DO_SCREEN_OFF) &&
                  (o.act & BALL_DO_SILENCE),
              "扣下：答案不见、熄屏、静音");
        o = ball_event(&b, BALL_EV_SHAKE_START);
        CHECK(b.state == BALL_DARK && !o.act, "扣着摇不算");
        o = ball_event(&b, BALL_EV_FACE_UP);
        CHECK(b.state == BALL_QUIET && (o.act & BALL_DO_SCREEN_ON) && (o.act & BALL_DO_PREPARE) && b.quiet < .5f,
              "翻回来就是问一次，静得短");
        CHECK(b.asks == 2, "扣下翻回算第二次问：%d", b.asks);
    }

    // 带着问题打开
    {
        ball_t b = fresh();
        ball_out_t o = ball_launch(&b, true, true);
        CHECK(b.state == BALL_QUESTION && ball_keep_screen_on(&b), "问题先显示着");
        o = ball_event(&b, BALL_EV_SHAKE_START);
        CHECK(b.state == BALL_QUESTION && !o.act, "问题显示着时摇不算");
        o = ball_tick(&b, 2.7f);
        CHECK(b.state == BALL_QUIET && (o.act & BALL_DO_CHURN) && (o.act & BALL_DO_PREPARE), "直接出答案：翻搅、静、浮");
        ball_t c = fresh();
        ball_launch(&c, true, false);
        ball_tick(&c, 2.7f);
        CHECK(c.state == BALL_IDLE, "不直接出答案：回到空着");
        ball_tick(&c, 1.f);
        CHECK(ball_hint(&c) == 2, "问题已经有了，提示只写「摇一摇」");
        ball_event(&c, BALL_EV_TAP);
        ball_tick(&c, 2.f);
        ball_event(&c, BALL_EV_RISEN);
        ball_event(&c, BALL_EV_KEY);
        ball_event(&c, BALL_EV_SUNK);
        ball_tick(&c, 1.f);
        CHECK(ball_hint(&c) == 1, "问过一次以后提示回到「想个问题，摇一摇」");
    }

    // 结果那句话
    {
        char buf[160];
        ball_t b = fresh();
        CHECK(ball_result(&b, false, NULL, buf, sizeof(buf)) == 0 && !buf[0], "一次没问不写结果");
        to_shown(&b);
        ball_result(&b, false, NULL, buf, sizeof(buf));
        CHECK(strstr(buf, "答案球说：") && strstr(buf, ball_text(b.last, false)), "问一次：%s", buf);
        ball_event(&b, BALL_EV_TAP);
        ball_tick(&b, 2.f);
        ball_event(&b, BALL_EV_RISEN);
        ball_result(&b, false, NULL, buf, sizeof(buf));
        CHECK(strstr(buf, "问了 2 次") && strstr(buf, ball_text(b.last, false)), "问两次：%s", buf);
        ball_result(&b, false, "今晚吃火锅吗", buf, sizeof(buf));
        CHECK(strstr(buf, "「今晚吃火锅吗」") && strstr(buf, ball_text(b.last, false)), "带着问题：%s", buf);
        ball_result(&b, true, "Pizza tonight?", buf, sizeof(buf));
        CHECK(strstr(buf, "Pizza tonight?") && strstr(buf, ball_text(b.last, true)), "英文：%s", buf);
        char tiny[8];
        const size_t n = ball_result(&b, false, NULL, tiny, sizeof(tiny));
        CHECK(n == strlen(tiny) && n < sizeof(tiny), "放不下时截断，不越界");
    }

    printf("mystic-ball ball tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
