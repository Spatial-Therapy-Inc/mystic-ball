// 遮罩的主机测试：转 0° 照抄、转 90° 点跑到该去的地方、模糊不丢总量又摊开、叠色的透明度和交叉、只写矩形里。
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../main/mask.h"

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

static uint8_t sa[40 * 20], da[60 * 60], ba[60 * 60], cb[60 * 60];
static uint16_t tmp[60 * 60];

int main(void) {
    // 一张 40×20 的遮罩：只有 (30, 5) 那一点是满的
    mask_t src = {sa, 40, 20};
    memset(sa, 0, sizeof(sa));
    sa[5 * 40 + 30] = 255;
    // 转 0°，放进 40×20：照抄
    static uint8_t same[40 * 20];
    mask_t s0 = {same, 40, 20};
    mask_rotate(&src, 0, &s0);
    CHECK(!memcmp(same, sa, sizeof(sa)), "转 0° 该照抄");
    // 转 90°（顺时针），放进 60×60：点的中心在源中心右边 10.5、上边 4.5 → 转完在中心右边 4.5、下边 10.5，
    // 也就是像素 (34, 40)
    mask_t dst = {da, 60, 60};
    mask_rotate(&src, 1.5707963f, &dst);
    int bx = -1, by = -1, peak = 0;
    for (int y = 0; y < 60; y++)
        for (int x = 0; x < 60; x++)
            if (da[y * 60 + x] > peak) peak = da[y * 60 + x], bx = x, by = y;
    CHECK(peak > 200 && bx == 34 && by == 40, "转 90° 点该到 (34, 40)，实际 (%d, %d)", bx, by);

    // 模糊：总量差不多不变，最亮的点变暗、周围有了值；radius 0 照抄
    memset(ba, 0, sizeof(ba));
    for (int y = 25; y < 35; y++)
        for (int x = 25; x < 35; x++) ba[y * 60 + x] = 200;
    mask_t box = {ba, 60, 60}, blurred = {cb, 60, 60};
    long before = 0, after = 0;
    for (int i = 0; i < 3600; i++) before += ba[i];
    mask_blur(&box, &blurred, 3, tmp);
    for (int i = 0; i < 3600; i++) after += cb[i];
    CHECK(labs(after - before) < before / 50, "模糊丢了总量：%ld → %ld", before, after);
    CHECK(cb[30 * 60 + 30] < 200 && cb[30 * 60 + 30] > 100 && cb[30 * 60 + 21] > 0 && cb[30 * 60 + 21] < 100,
          "模糊该摊开：中间 %d，外边 %d", cb[30 * 60 + 30], cb[30 * 60 + 21]);
    mask_blur(&box, &blurred, 0, tmp);
    CHECK(!memcmp(cb, ba, sizeof(ba)), "半径 0 该照抄");
    mask_blur(&box, &box, 2, tmp);  // 原地也行
    CHECK(ba[30 * 60 + 30] < 200 && ba[30 * 60 + 23] > 0, "原地模糊");

    // 叠色：遮罩 255、opa 255 → 换成颜色；opa 0 不动；交叉 f = 1 用第二张；只写矩形里
    uint8_t one[4] = {255, 128, 0, 255}, zero[4] = {0, 0, 255, 0};
    mask_t m1 = {one, 4, 1}, m0 = {zero, 4, 1};
    uint16_t row[8];
    for (int i = 0; i < 8; i++) row[i] = 0;
    mask_blend(row, 8, 0, 0, 8, 1, &m1, NULL, 0, 2, 0, 0xFFFFFF, 255, false);
    CHECK(row[2] == 0xFFFF && row[4] == 0 && row[5] == 0xFFFF && row[0] == 0 && row[7] == 0, "叠色的位置和透明度不对");
    CHECK((row[3] >> 11) >= 14 && (row[3] >> 11) <= 17, "一半透明该在中间：%04X", row[3]);
    for (int i = 0; i < 8; i++) row[i] = 0;
    mask_blend(row, 8, 0, 0, 8, 1, &m1, NULL, 0, 2, 0, 0xFFFFFF, 0, false);
    CHECK(!row[2], "opa 0 不该画");
    mask_blend(row, 8, 0, 0, 8, 1, &m1, &m0, 1.f, 2, 0, 0xFFFFFF, 255, false);
    CHECK(row[2] == 0 && row[4] == 0xFFFF, "交叉 f = 1 该完全是第二张");
    for (int i = 0; i < 8; i++) row[i] = 0;
    mask_blend(row + 3, 8, 3, 0, 2, 1, &m1, NULL, 0, 2, 0, 0xFFFFFF, 255, false);  // 矩形只有 x 3..4
    CHECK(row[2] == 0 && row[5] == 0 && (row[3] >> 11) > 10 && row[4] == 0, "只该写矩形 3..4");
    uint16_t be[2] = {0x00F8, 0x00F8};  // 大端的纯红
    uint8_t half[2] = {128, 255};
    mask_t mh = {half, 2, 1};
    mask_blend(be, 2, 0, 0, 2, 1, &mh, NULL, 0, 0, 0, 0x0000FF, 255, true);
    CHECK(be[1] == 0x1F00, "大端叠蓝不对：%04X", be[1]);

    // 找有字的那块、裁出来：裁完内容还在原来的相对位置
    static uint8_t cbuf[20 * 10];
    memset(cbuf, 0, sizeof(cbuf));
    cbuf[3 * 20 + 5] = 9, cbuf[6 * 20 + 12] = 7;
    mask_t cm = {cbuf, 20, 10};
    int qx, qy, qw, qh;
    CHECK(mask_bbox(&cm, &qx, &qy, &qw, &qh) && qx == 5 && qy == 3 && qw == 8 && qh == 4, "外接矩形不对：%d %d %d %d", qx,
          qy, qw, qh);
    mask_crop(&cm, qx, qy, qw, qh);
    CHECK(cm.w == 8 && cm.h == 4 && cm.a[0] == 9 && cm.a[3 * 8 + 7] == 7, "裁完内容不对");
    static uint8_t empty[16];
    mask_t em = {empty, 4, 4};
    memset(empty, 0, sizeof(empty));
    CHECK(!mask_bbox(&em, &qx, &qy, &qw, &qh), "全空该回 false");

    printf("mystic-ball mask tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
