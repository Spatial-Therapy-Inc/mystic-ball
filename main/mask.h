// 字的遮罩（只有透明度的一张图，A8）：转到朝向、几档模糊、叠到画面上。纯 C，主机测试见 test/test_mask.c。
// 真机上字由 LVGL 画成遮罩（字体在那边），之后的事都在这里：答案在「静」的时候按最后的朝向转好、算出几档模糊；
// 显字时两档之间交叉淡入，提示和问题从深处浮上来也一样。
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t *a;  // w×h 个透明度，0..255，一行接一行
    int w, h;
} mask_t;

/** 把 src 绕中心顺时针转 ang 弧度，放进 dst 的正中（dst 一般是方的，边长够装下转过的 src：对角线长）。双线性。 */
void mask_rotate(const mask_t *src, float ang, mask_t *dst);
/** 三遍方框模糊，近似高斯；radius 0 就是照抄。tmp 至少 w×h 个 uint16_t。src 和 dst 可以是同一张。 */
void mask_blur(const mask_t *src, mask_t *dst, int radius, uint16_t *tmp);
/** 不透明的那一块（透明度不为 0 的像素的外接矩形）；全空回 false。 */
bool mask_bbox(const mask_t *m, int *x, int *y, int *w, int *h);
/** 原地裁成 (x, y) 起 w×h 一块（行挪到一起，m->w、m->h 跟着变）。 */
void mask_crop(mask_t *m, int x, int y, int w, int h);
/** 叠色：遮罩左上角放在整帧的 (mx, my)，颜色 rgb（0xRRGGBB），透明度 = 遮罩 × opa / 255；只写矩形 w×h（约定同
 *  liquid.h）。b 不是 NULL 时在 a、b 两张之间交叉：遮罩 = a·(1−f) + b·f（两张一样大）。 */
void mask_blend(uint16_t *dst, int stride, int x0, int y0, int w, int h, const mask_t *a, const mask_t *b, float f,
                int mx, int my, uint32_t rgb, int opa, bool swap);
