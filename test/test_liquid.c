// 液体的主机测试：噪声、颜色表、着色只写圆里、玻璃边只写圆外、同样的参数画出同样的图。
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../main/liquid.h"

static int checks, fails;
#define CHECK(c, ...)                                         \
    do {                                                      \
        checks++;                                             \
        if (!(c)) {                                           \
            fails++;                                          \
            printf("不过 %s:%d：", __FILE__, __LINE__);       \
            printf(__VA_ARGS__);                              \
            printf("\n");                                     \
        }                                                     \
    } while (0)

#define W 466
#define SENTINEL 0xABCD

static uint8_t noise[LIQ_NOISE * LIQ_NOISE], noise2[LIQ_NOISE * LIQ_NOISE];
static uint16_t lut[256], lut_sw[256];
static uint16_t buf[W * W], buf2[W * W];

static float radius(int x, int y) { return hypotf((float)x + .5f - 233.f, (float)y + .5f - 233.f); }

static unsigned long sum_luma(const uint16_t *b, int x0, int y0, int n) {
    unsigned long s = 0;
    for (int y = y0; y < y0 + n; y++)
        for (int x = x0; x < x0 + n; x++) s += (b[y * W + x] >> 11) + ((b[y * W + x] >> 5) & 63) + (b[y * W + x] & 31);
    return s;
}

int main(void) {
    // 噪声：拉满 0..255、平均在中间、种子一样就一样、可平铺（左右、上下两边接得上）
    liq_make_noise(noise, 7);
    int mn = 255, mx = 0;
    long sum = 0;
    for (int i = 0; i < LIQ_NOISE * LIQ_NOISE; i++) {
        if (noise[i] < mn) mn = noise[i];
        if (noise[i] > mx) mx = noise[i];
        sum += noise[i];
    }
    CHECK(mn == 0 && mx == 255, "噪声要拉满 0..255，实际 %d..%d", mn, mx);
    const long mean = sum / (LIQ_NOISE * LIQ_NOISE);
    CHECK(mean > 80 && mean < 175, "噪声平均 %ld，偏得太多", mean);
    liq_make_noise(noise2, 7);
    CHECK(!memcmp(noise, noise2, sizeof(noise)), "同一个种子两次的噪声不一样");
    liq_make_noise(noise2, 8);
    CHECK(memcmp(noise, noise2, sizeof(noise)), "换了种子噪声没变");
    int seam = 0;
    for (int i = 0; i < LIQ_NOISE; i++) {
        const int h = abs(noise[i * LIQ_NOISE + LIQ_NOISE - 1] - noise[i * LIQ_NOISE]);
        const int v = abs(noise[(LIQ_NOISE - 1) * LIQ_NOISE + i] - noise[i]);
        if (h > seam) seam = h;
        if (v > seam) seam = v;
    }
    CHECK(seam <= 40, "平铺的接缝跳了 %d 档", seam);

    // 颜色和颜色表
    CHECK(liq_rgb565(0xDF795D, false) == 0xDBCB, "珊瑚色的 RGB565 算错了：%04X", liq_rgb565(0xDF795D, false));
    CHECK(liq_rgb565(0xDF795D, true) == 0xCBDB, "大端的字节没对调");
    CHECK(liq_mix(0x000000, 0xFFFFFF, .5f) == 0x808080, "混色算错了：%06X", (unsigned)liq_mix(0, 0xFFFFFF, .5f));
    const uint32_t rgb[3] = {0x000000, 0x808080, 0xFFFFFF};
    const float at[3] = {0, .5f, 1};
    liq_make_lut(lut, rgb, at, 3, false);
    liq_make_lut(lut_sw, rgb, at, 3, true);
    CHECK(lut[0] == 0x0000 && lut[255] == 0xFFFF, "颜色表两头不对：%04X %04X", lut[0], lut[255]);
    CHECK(lut_sw[100] == (uint16_t)((lut[100] >> 8) | (lut[100] << 8)), "大端颜色表没对调");
    int mono = 1;
    for (int i = 1; i < 256; i++)
        if ((lut[i] >> 11) < (lut[i - 1] >> 11)) mono = 0;
    CHECK(mono, "从黑到白的颜色表不是越来越亮");

    // 着色：只写圆里，圆里都写到，每 2×2 一个值，同样的参数同样的图，位移会变图，光会变亮
    for (int i = 0; i < W * W; i++) buf[i] = SENTINEL;
    liq_frame_t f = {.amp = .3f};
    liq_render(noise, lut, &f, buf, W, 233, 233);
    int outside = 0, missed = 0, blocks = 0;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            const float r = radius(x, y);
            if (r > LIQ_R + 2.5f && buf[y * W + x] != SENTINEL) outside++;
            if (r < LIQ_R - 4.f && buf[y * W + x] == SENTINEL) missed++;
        }
    for (int y = 27; y < 439; y += 2)
        for (int x = 27; x < 439; x += 2) {
            const uint16_t c = buf[y * W + x];
            if (c == SENTINEL) continue;
            if (buf[y * W + x + 1] != c || buf[(y + 1) * W + x] != c || buf[(y + 1) * W + x + 1] != c) blocks++;
        }
    CHECK(outside == 0, "圆外被写了 %d 个像素", outside);
    CHECK(missed == 0, "圆里有 %d 个像素没写到", missed);
    CHECK(blocks == 0, "有 %d 个 2×2 块里颜色不一样", blocks);
    memcpy(buf2, buf, sizeof(buf));
    liq_render(noise, lut, &f, buf2, W, 233, 233);
    CHECK(!memcmp(buf, buf2, sizeof(buf)), "同样的参数画了两张不一样的图");
    liq_frame_t moved = f;
    moved.dx = 20;
    liq_render(noise, lut, &moved, buf2, W, 233, 233);
    CHECK(memcmp(buf, buf2, sizeof(buf)), "液体位移了，图却没变");
    liq_frame_t lit = f;
    lit.glow = .2f;
    liq_render(noise, lut, &lit, buf2, W, 233, 233);
    CHECK(sum_luma(buf2, 213, 213, 40) > sum_luma(buf, 213, 213, 40), "三角背后的光没让中间变亮");

    // 玻璃边：只写 r ≥ LIQ_R − LIQ_SEAM，里面的液体不动；最外面是 outside。先画边再画液体，一个缝都不留
    memcpy(buf2, buf, sizeof(buf));
    liq_paint_rim(buf2, W, 0, 0, W, W, 233, 233, 233, 0x404040, 0x171C19, 0x050505, 0x000000, false);
    int inner_changed = 0, rim_missing = 0;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            const float r = radius(x, y);
            if (r < LIQ_R - LIQ_SEAM && buf2[y * W + x] != buf[y * W + x]) inner_changed++;
            if (r >= LIQ_R && buf2[y * W + x] == SENTINEL) rim_missing++;
        }
    CHECK(inner_changed == 0, "画玻璃边改了圆里 %d 个像素", inner_changed);
    CHECK(rim_missing == 0, "玻璃边漏了 %d 个像素", rim_missing);
    CHECK(buf2[0] == 0x0000, "屏幕角上（圆外）该是 outside");
    for (int i = 0; i < W * W; i++) buf2[i] = SENTINEL;
    liq_paint_rim(buf2, W, 0, 0, W, W, 233, 233, 233, 0x404040, 0x171C19, 0x050505, 0x000000, false);
    liq_render(noise, lut, &f, buf2, W, 233, 233);
    int holes = 0;
    for (int i = 0; i < W * W; i++) holes += buf2[i] == SENTINEL;
    CHECK(holes == 0, "边加液体之后还有 %d 个像素没画（真机上是彩色碎点）", holes);

    // 一条一条画（18 行一条、只盖住这几行的弦），拼起来跟整帧画的一样
    static uint16_t band[W * 18];
    int band_diff = 0;
    for (int y0 = 0; y0 < W; y0 += 18) {
        const int rows = y0 + 18 <= W ? 18 : W - y0;
        for (int i = 0; i < W * 18; i++) band[i] = SENTINEL;
        liq_paint_rim(band, W, 0, y0, W, rows, 233, 233, 233, 0x404040, 0x171C19, 0x050505, 0x000000, false);
        liq_render_rect(noise, lut, &f, band, W, 0, y0, W, rows, 233, 233);
        for (int j = 0; j < rows; j++)
            for (int x = 0; x < W; x++) band_diff += band[j * W + x] != buf2[(y0 + j) * W + x];
    }
    CHECK(band_diff == 0, "一条条画和整帧画差了 %d 个像素", band_diff);
    // 任意一块矩形（左边界落在 2×2 块中间、上边界是奇数行）：里面的像素和整帧画的一样，外面一个不写
    {
        enum { RX = 101, RY = 77, RW = 180, RH = 33 };
        static uint16_t rect[RW * RH + 64];
        for (int i = 0; i < RW * RH + 64; i++) rect[i] = SENTINEL;
        liq_render_rect(noise, lut, &f, rect, RW, RX, RY, RW, RH, 233, 233);
        int diff = 0, spill = 0;
        for (int j = 0; j < RH; j++)
            for (int i = 0; i < RW; i++) {
                // 取样坐标从行头累加和直接算出来，浮点最后一位会不同，颜色表差一档：每个通道允许差 1
                const uint16_t want = buf[(RY + j) * W + RX + i], got = rect[j * RW + i];
                if (want == SENTINEL) continue;
                const int dr = abs((want >> 11) - (got >> 11)), dg = abs(((want >> 5) & 63) - ((got >> 5) & 63));
                const int db = abs((want & 31) - (got & 31));
                if (got == SENTINEL || dr > 1 || dg > 1 || db > 1) diff++;
            }
        for (int i = RW * RH; i < RW * RH + 64; i++) spill += rect[i] != SENTINEL;
        CHECK(diff == 0, "矩形里有 %d 个像素没画、或者和整帧画的差了不止一档", diff);
        CHECK(spill == 0, "写出了矩形外面 %d 个像素", spill);
    }

    // 叠一张 RGB565A8：透明的地方不动，不透明的地方换成三角，一半透明的取中间；大端的照样对
    static uint8_t spr[4 * 1 * 3];
    uint16_t *spr_rgb = (uint16_t *)spr;
    uint8_t *spr_a = spr + 4 * 2;
    for (int i = 0; i < 4; i++) spr_rgb[i] = 0xFFFF;
    spr_a[0] = 0, spr_a[1] = 255, spr_a[2] = 128, spr_a[3] = 255;
    uint16_t row[4] = {0, 0, 0, 0};
    liq_blend_rgb565a8(row, 4, 0, 0, spr, 4, 1, 255, false);
    CHECK(row[0] == 0 && row[1] == 0xFFFF, "透明不该动、不透明该换：%04X %04X", row[0], row[1]);
    CHECK((row[2] >> 11) >= 14 && (row[2] >> 11) <= 17, "一半透明该在中间：%04X", row[2]);
    uint16_t row2[4] = {0, 0, 0, 0};
    liq_blend_rgb565a8(row2, 4, 0, 0, spr, 4, 1, 0, false);
    CHECK(!row2[1], "整体透明度 0 不该画");
    uint16_t row3[4] = {0x00F8, 0x00F8, 0x00F8, 0x00F8};  // 大端的纯红
    liq_blend_rgb565a8(row3, 4, 0, 0, spr, 4, 1, 255, true);
    CHECK(row3[0] == 0x00F8 && row3[1] == 0xFFFF, "大端叠得不对：%04X %04X", row3[0], row3[1]);
    CHECK(((row3[2] >> 8) | ((row3[2] & 0xFF) << 8)) >> 11 == 31, "大端一半透明时红色该还满着：%04X", row3[2]);

    // 平滑版（4×4 取样加插值）：只写圆里、圆里一个不漏；分条、任意矩形都和整帧一样；相邻像素变化小，没有方块
    {
        static uint8_t grid[LIQ_GRID_BYTES(W, W)];
        static uint16_t sm[W * W], part[W * W];
        for (int i = 0; i < W * W; i++) sm[i] = SENTINEL;
        liq_render_smooth(noise, lut, &f, sm, W, 0, 0, W, W, 233, 233, grid);
        int out = 0, miss = 0;
        for (int y = 0; y < W; y++)
            for (int x = 0; x < W; x++) {
                const float r = radius(x, y);
                if (r > LIQ_R + .01f && sm[y * W + x] != SENTINEL) out++;
                if (r < LIQ_R - .01f && sm[y * W + x] == SENTINEL) miss++;
            }
        CHECK(out == 0, "平滑版写到了圆外 %d 个像素", out);
        CHECK(miss == 0, "平滑版圆里漏了 %d 个像素", miss);
        for (int i = 0; i < W * W; i++) part[i] = SENTINEL;
        for (int y0 = 0; y0 < W; y0 += 24) {
            const int rows = y0 + 24 <= W ? 24 : W - y0;
            liq_render_smooth(noise, lut, &f, part + y0 * W, W, 0, y0, W, rows, 233, 233, grid);
        }
        CHECK(!memcmp(part, sm, sizeof(sm)), "平滑版一条条画和整帧画不一样");
        enum { RX = 101, RY = 77, RW = 180, RH = 33 };
        static uint16_t rect[RW * RH];
        for (int i = 0; i < RW * RH; i++) rect[i] = SENTINEL;
        liq_render_smooth(noise, lut, &f, rect, RW, RX, RY, RW, RH, 233, 233, grid);
        int rdiff = 0;
        for (int j = 0; j < RH; j++)
            for (int i = 0; i < RW; i++) rdiff += rect[j * RW + i] != sm[(RY + j) * W + RX + i];
        CHECK(rdiff == 0, "平滑版画一块矩形和整帧差了 %d 个像素", rdiff);
        int jump = 0;
        for (int y = 30; y < W - 30; y++)
            for (int x = 30; x < W - 31; x++) {
                const uint16_t a = sm[y * W + x], b = sm[y * W + x + 1];
                if (a == SENTINEL || b == SENTINEL) continue;
                const int d = abs((a >> 11) - (b >> 11));
                if (d > jump) jump = d;
            }
        CHECK(jump <= 2, "平滑版相邻两个像素跳了 %d 档（5 位红色），有方块感", jump);

        // 墨：什么都没有的墨（不浓、不收、不转）画出来和没有墨一模一样
        static liq_ink_t ink;
        static uint16_t wi[W * W];
        liq_ink_prepare(&ink, 0, 0, 0, 120, 0, 0, 1);
        liq_frame_t fi = f;
        fi.ink = &ink;
        liq_render_smooth(noise, lut, &fi, wi, W, 0, 0, W, W, 233, 233, grid);
        int nd = 0;
        for (int i = 0; i < W * W; i++) nd += sm[i] != SENTINEL && wi[i] != sm[i];
        CHECK(nd == 0, "空的墨改了 %d 个像素", nd);
        // 纹理收得再紧、转得再多，露出 0 时也看不见（散完以后转和收归零不会跳）
        liq_ink_prepare(&ink, 30, 20, 0, 120, .95f, 5.f, 0);
        liq_render_smooth(noise, lut, &fi, wi, W, 0, 0, W, W, 233, 233, grid);
        nd = 0;
        for (int i = 0; i < W * W; i++) nd += sm[i] != SENTINEL && wi[i] != sm[i];
        CHECK(nd == 0, "纹理露出 0 时还改了 %d 个像素", nd);
        // 露出一半：和全露出、平常的都不一样
        liq_ink_prepare(&ink, 30, 20, 0, 120, .95f, 5.f, .5f);
        liq_render_smooth(noise, lut, &fi, wi, W, 0, 0, W, W, 233, 233, grid);
        nd = 0;
        for (int i = 0; i < W * W; i++) nd += sm[i] != SENTINEL && wi[i] != sm[i];
        CHECK(nd > 1000, "纹理露出一半时该看得出（只差 %d 个像素）", nd);
        // 浓的墨：中间亮了，离得远的地方（四周清一点）暗了一点；表的两头对
        liq_ink_prepare(&ink, 10, -6, .4f, 80, .9f, 2.5f, 1);
        CHECK(fabsf(ink.g[0] - 1) < 1e-6f && ink.g[LIQ_INK_N] < 1e-3f && fabsf(ink.c[0] - 1.9f * cosf(2.5f)) < 1e-4f,
              "墨的表两头不对：g %.3f..%.4f、c0 %.3f", ink.g[0], ink.g[LIQ_INK_N], ink.c[0]);
        for (int i = 0; i < W * W; i++) wi[i] = SENTINEL;
        liq_render_smooth(noise, lut, &fi, wi, W, 0, 0, W, W, 233, 233, grid);
        CHECK(sum_luma(wi, 233 + 10 - 20, 233 - 6 - 20, 40) > sum_luma(sm, 233 + 10 - 20, 233 - 6 - 20, 40) * 12 / 10,
              "墨的中间该亮起来");
        CHECK(sum_luma(wi, 233 - 160, 233 - 20, 30) < sum_luma(sm, 233 - 160, 233 - 20, 30), "墨的四周该清一点");
        // 有墨时一条条画也和整帧一样
        for (int i = 0; i < W * W; i++) part[i] = SENTINEL;
        for (int y0 = 0; y0 < W; y0 += 24) {
            const int rows = y0 + 24 <= W ? 24 : W - y0;
            liq_render_smooth(noise, lut, &fi, part + y0 * W, W, 0, y0, W, rows, 233, 233, grid);
        }
        int pd = 0;
        for (int i = 0; i < W * W; i++) pd += wi[i] != SENTINEL && part[i] != wi[i];
        CHECK(pd == 0, "有墨时一条条画和整帧画差了 %d 个像素", pd);
    }

    printf("mystic-ball host tests: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
