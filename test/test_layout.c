// 排字的主机测试：用假的字宽（中文一个字一个字号宽，英文平均 0.55 个字号），40 句都放得下、拼回来是原话、
// 每行不超过 280、几行上下居中。
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../main/ball.h"
#include "../main/layout.h"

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

static int fake_measure(const char *text, int px, void *ctx) {
    (void)ctx;
    float w = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p;) {
        if (*p >= 0xE0) w += (float)px, p += 3;
        else if (*p >= 0xC0) w += (float)px * .55f, p += 2;
        else w += (float)px * .55f, p++;
    }
    return (int)(w + .5f);
}

int main(void) {
    const int mw = 280;
    for (int i = 0; i < BALL_ANSWERS; i++) {
        for (int lang = 0; lang < 2; lang++) {
            const char *text = lang ? ball_answers[i].en : ball_answers[i].zh;
            lay_result_t r;
            lay_answer(text, !lang, mw, fake_measure, NULL, &r);
            CHECK(r.fit, "放不下：%s", text);
            CHECK(r.n >= 1 && r.n <= 3 && (r.size == 24 || r.size == 22 || r.size == 20), "%s：%d 行 %d 号", text, r.n,
                  r.size);
            // 拼回来是原话（英文按空格拼）
            char joined[128] = "";
            for (int k = 0; k < r.n; k++) {
                if (lang && k) strcat(joined, " ");
                strcat(joined, r.lines[k]);
            }
            CHECK(!strcmp(joined, text), "拼回来不是原话：%s ≠ %s", joined, text);
            // 每行都不超过 280，最宽那行就是 w；几行一起上下居中
            int wmax = 0;
            for (int k = 0; k < r.n; k++) {
                const int w = fake_measure(r.lines[k], r.size, NULL);
                if (w > wmax) wmax = w;
            }
            CHECK(wmax <= mw && wmax == r.w, "%s：最宽 %d（报的 %d）", text, wmax, r.w);
            const float top = r.y0 - (float)r.lh / 2, bottom = r.y0 + (float)(r.n - 1) * (float)r.lh + (float)r.lh / 2;
            CHECK(fabsf(top + bottom) < .01f, "%s 的字块没居中：%.1f..%.1f", text, top, bottom);
        }
        lay_result_t r;
        lay_answer(ball_answers[i].zh, true, mw, fake_measure, NULL, &r);
        CHECK(r.size == 24 && r.n == 1, "中文「%s」该一行 24 号（%d 行 %d 号）", ball_answers[i].zh, r.n, r.size);
    }
    // 最长的英文要两行，24 号，断得匀（最宽那行比整句的一半宽不了多少）
    lay_result_t r;
    lay_answer("The stars shake their heads", false, mw, fake_measure, NULL, &r);
    CHECK(r.fit && r.n == 2 && r.size == 24, "最长的英文：%d 行 %d 号", r.n, r.size);
    CHECK(r.w < fake_measure("The stars shake their heads", 24, NULL) * 6 / 10, "最长的英文断得不匀：%s / %s", r.lines[0],
          r.lines[1]);
    // 太长放不下：fit 为假，但还是给出 20 号三行的排法
    lay_answer("This sentence is far far too long to ever fit on three short lines in the middle of the little ball",
               false, mw, fake_measure, NULL, &r);
    CHECK(!r.fit && r.size == 20 && r.n == 3 && r.lines[0][0], "放不下时该给 20 号三行的排法");
    // 空串
    lay_answer("", true, mw, fake_measure, NULL, &r);
    CHECK(r.n == 0 && !r.fit, "空串不排");

    printf("mystic-ball layout tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
