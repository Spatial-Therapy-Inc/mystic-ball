// 颗粒和气泡的主机测试：一直待在窗口里、数量有上限、气泡会破、画的时候只碰窗口里和矩形里的像素。
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../main/motes.h"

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

#define W 466
static uint16_t buf[W * W], buf2[W * W];

int main(void) {
    motes_t m;
    motes_init(&m, 24, 190, 7);
    CHECK(m.n == 24, "颗粒数 %d", m.n);
    motes_t big;
    motes_init(&big, 999, 190, 7);
    CHECK(big.n == MOTES_MAX, "颗粒数要封顶在 %d", MOTES_MAX);

    // 摇 3 秒（液体来回晃），再静 20 秒：颗粒一直在窗口附近，气泡都会破
    int pops = 0, max_alive = 0;
    float worst = 0;
    for (int i = 0; i < 23 * 30; i++) {
        const float t = (float)i / 30.f, shaking = t < 3.f ? 1.f : 0.f;
        const float dx = 30.f * sinf(t * 7.f) * shaking, dy = 12.f * cosf(t * 5.f) * shaking;
        pops += motes_step(&m, 1.f / 30, shaking, dx, dy, t < 3.f, false, false, 0, -1);
        for (int k = 0; k < m.n; k++) {
            const float r = hypotf(m.m[k].x, m.m[k].y);
            if (r > worst) worst = r;
        }
        int alive = 0;
        for (int k = 0; k < BUBBLES_MAX; k++) alive += m.b[k].alive;
        if (alive > max_alive) max_alive = alive;
    }
    CHECK(worst < 190 + 10 + 40, "颗粒跑出了窗口：%.0f", worst);
    CHECK(max_alive > 3 && max_alive <= BUBBLES_MAX, "摇的时候该冒一些气泡（最多同时 %d 个）", max_alive);
    CHECK(pops > 3, "气泡该会破（破了 %d 个）", pops);
    // 竖着拿：气泡往「上」漂
    motes_t u;
    motes_init(&u, 0, 190, 3);
    motes_bubble(&u, 0, 50, 3);
    for (int i = 0; i < 30; i++) motes_step(&u, 1.f / 30, 0, 0, 0, false, true, false, 0, -1);
    CHECK(u.b[0].alive && u.b[0].y < 50 - 15, "竖着拿时气泡该往上漂（y = %.1f）", u.b[0].y);
    // 平放：朝人浮上来，过几秒破掉
    motes_t f;
    motes_init(&f, 0, 190, 3);
    motes_bubble(&f, 0, 0, 3);
    int fp = 0;
    for (int i = 0; i < 6 * 30; i++) fp += motes_step(&f, 1.f / 30, 0, 0, 0, false, true, true, 0, 0);
    CHECK(fp == 1 && !f.b[0].alive, "平放时气泡该浮上来破掉");
    // 扣着、息屏：不冒新的
    motes_t q;
    motes_init(&q, 0, 190, 9);
    for (int i = 0; i < 30 * 30; i++) motes_step(&q, 1.f / 30, 1, 0, 0, true, true, false, 0, -1);
    int qa = 0;
    for (int k = 0; k < BUBBLES_MAX; k++) qa += q.b[k].alive;
    CHECK(qa == 0, "扣着时不该冒泡");

    // 画：只碰窗口附近的像素；分两半画和整帧画一样
    motes_init(&m, 40, 190, 11);
    for (int i = 0; i < 60; i++) motes_step(&m, 1.f / 30, .8f, 0, 0, true, false, false, 0, -1);
    for (int i = 0; i < W * W; i++) buf[i] = 0x1234;
    motes_draw(&m, buf, W, 0, 0, W, W, 233, 233, 5, -3, 0, 1, .3f, 0xF3E6C8, false, 1e9f);
    bubbles_draw(&m, buf, W, 0, 0, W, W, 233, 233, 5, -3, false, 0xF3E6C8, false, 1e9f);
    int far = 0, touched = 0;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            if (buf[y * W + x] == 0x1234) continue;
            touched++;
            if (hypotf((float)x + .5f - 233, (float)y + .5f - 233) > 190 + 10 + 40 + 12) far++;
        }
    CHECK(touched > 50, "颗粒和气泡该画出来（只碰了 %d 个像素）", touched);
    CHECK(far == 0, "画到窗口外面去了：%d 个像素", far);
    for (int i = 0; i < W * W; i++) buf2[i] = 0x1234;
    for (int half = 0; half < 2; half++) {
        const int ya = half ? 233 : 0, h = half ? W - 233 : 233;
        motes_draw(&m, buf2 + ya * W, W, 0, ya, W, h, 233, 233, 5, -3, 0, 1, .3f, 0xF3E6C8, false, 1e9f);
        bubbles_draw(&m, buf2 + ya * W, W, 0, ya, W, h, 233, 233, 5, -3, false, 0xF3E6C8, false, 1e9f);
    }
    CHECK(!memcmp(buf, buf2, sizeof(buf)), "分两半画和整帧画不一样");
    // 只画深处的（z ≥ 0.5）比全画碰的像素少
    for (int i = 0; i < W * W; i++) buf2[i] = 0x1234;
    motes_draw(&m, buf2, W, 0, 0, W, W, 233, 233, 5, -3, .5f, 1, .3f, 0xF3E6C8, false, 1e9f);
    int deep = 0;
    for (int i = 0; i < W * W; i++) deep += buf2[i] != 0x1234;
    CHECK(deep > 0 && deep < touched, "只画深处的颗粒：%d / %d", deep, touched);

    // 按圆裁：clip 以外一个像素都不写（窗口外是静止的玻璃边，写上去就一直留着）
    for (int i = 0; i < 60; i++) motes_step(&m, 1.f / 30, 1, 25, -10, true, false, false, 0, -1);
    for (int i = 0; i < W * W; i++) buf2[i] = 0x1234;
    motes_draw(&m, buf2, W, 0, 0, W, W, 233, 233, 25, -10, 0, 1, .3f, 0xF3E6C8, false, 150.f);
    bubbles_draw(&m, buf2, W, 0, 0, W, W, 233, 233, 25, -10, false, 0xF3E6C8, false, 150.f);
    int outside = 0;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++)
            if (buf2[y * W + x] != 0x1234 && hypotf((float)x + .5f - 233, (float)y + .5f - 233) > 150.f) outside++;
    CHECK(outside == 0, "按圆裁以后还写到了圆外 %d 个像素", outside);

    printf("mystic-ball motes tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
