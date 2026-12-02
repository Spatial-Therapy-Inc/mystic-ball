// 答案球的液体：可平铺的噪声纹理、颜色表、着色、玻璃边。纯 C，不依赖 ESP-IDF，主机测试见 test/test_liquid.c。
// 画法和原型 mystic-ball-design/prototype.html 一样：两层噪声叠起来，加上中间透光、定住时那一闪，查颜色表；墨聚成字时取纹理的
// 坐标往墨的中心收、绕它转，再加一团带纹理的亮（第三层噪声）。
//
// 「矩形」的约定：dst 是一块矩形的左上角，这块矩形在整帧里从 (x0, y0) 开始，每行 stride 个像素；
// 圆心 (cx, cy) 用整帧的坐标。这样同一个函数既能画整帧，也能只画一条（真机上一条条算进内部 RAM 再送屏）。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LIQ_NOISE 128  // 噪声纹理的边长，可平铺
#define LIQ_R     206  // 液体窗口的半径（全分辨率像素）
#define LIQ_SEAM  4    // 玻璃边往窗口里多画几圈像素，盖住液体按 2×2 画留下的缝

// 墨聚成字：液体里那团墨。界面每帧用 liq_ink_prepare 填一次，两个核画的时候只读。
// 转、收、亮的形状都只跟到墨中心的距离有关，预先按距离的平方算成表，格点上只查表插值，不算 exp、sin、cos。
#define LIQ_INK_N 256
typedef struct {
    float x, y;     // 中心，相对窗口圆心（已经算上液体的晃）
    float a;        // 多浓：加到液体亮度上
    float mix;      // 收过、转过的纹理露出多少（1 全是；小于 1 时和平常的纹理交叉，多取两次样）
    float inv_bin;  // 到中心距离的平方 × inv_bin = 表的下标
    float c[LIQ_INK_N + 1], s[LIQ_INK_N + 1];  // 取纹理的坐标绕中心转、往外放：cos·放大、sin·放大
    float g[LIQ_INK_N + 1];                    // 那团亮的形状 exp(−d²/sig²)
} liq_ink_t;

// 一帧的参数，坐标都是全分辨率、相对窗口圆心
typedef struct {
    float dx, dy;     // 液体相对机身的位移（惯性）
    float f1x, f1y;   // 第一层噪声的漂移
    float f2x, f2y;   // 第二层噪声（旋转过、更细）的漂移
    float amp;        // 浑浊的幅度：0.06 静着，摇起来到 0.6 左右
    float glow;       // 一团光（定住时闪一下），0 没有
    float gx, gy;     // 光的中心
    const liq_ink_t *ink;  // 墨聚成字那团墨，NULL 没有（只有平滑版画它）
    float f3x, f3y;   // 第三层噪声（墨的纹理，更细）的漂移
} liq_frame_t;

/** 0xRRGGBB 按 t 混合（t 在 0..1）。 */
uint32_t liq_mix(uint32_t a, uint32_t b, float t);
/** 0xRRGGBB 换成 RGB565；swap 为真时高低字节对调（面板要的大端）。 */
uint16_t liq_rgb565(uint32_t rgb, bool swap);
/** 生成可平铺的噪声（LIQ_NOISE × LIQ_NOISE，四层，拉伸到 0..255）。种子一样结果就一样。 */
void liq_make_noise(uint8_t *noise, uint32_t seed);
/** 颜色表：n 个色标（at 从 0 升到 1），线性插值成 256 档。 */
void liq_make_lut(uint16_t *lut, const uint32_t *rgb, const float *at, int n, bool swap);

/** 填墨的表：离中心 (x, y) 越近，取纹理的地方越往外（放大 1 + pull·w）、转得越多（swirl·w 弧度），
 *  w = exp(−d²/185²)；那团亮按 exp(−d²/sig²) 往外淡，浓度 a；收过转过的纹理露出 mix。 */
void liq_ink_prepare(liq_ink_t *k, float x, float y, float a, float sig, float pull, float swirl, float mix);

/** 液体：只写圆里、又在矩形 w×h 里的像素，每 2×2 一个值（块骑在矩形边上时只写里面那半）。不画墨。 */
void liq_render_rect(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride,
                     int x0, int y0, int w, int h, int cx, int cy);
/** 平滑版（真机用）：每 LIQ_GRID×LIQ_GRID 像素在格点上算一次，像素在格点间双线性插值，取样少三分之二，也没有
 *  2×2 的方块感；按行精确算到圆边（像素中心在半径 LIQ_R 以内的都写到）。grid 是调用的人给的草稿纸，至少
 *  LIQ_GRID_BYTES(w, h) 字节；两个核同时画，各用各的。同样的参数，分条画和整帧画一个像素都不差。 */
#define LIQ_GRID 4
#define LIQ_GRID_BYTES(w, h) (((w) / LIQ_GRID + 3) * ((h) / LIQ_GRID + 3))
void liq_render_smooth(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride,
                       int x0, int y0, int w, int h, int cx, int cy, uint8_t *grid);
/** 整帧：liq_render_rect 从 (0, 0) 起、不限行。 */
void liq_render(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride, int cx,
                int cy);
/** 玻璃边：矩形 w×h 里 r ≥ LIQ_R − LIQ_SEAM 的像素；到 rim_out 为止从 edge 过渡到 paper 再到 outer，再往外是
 *  outside。圆里面整段跳过，只画一条时很快。 */
void liq_paint_rim(uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, int rim_out, uint32_t edge,
                   uint32_t paper, uint32_t outer, uint32_t outside, bool swap);
/** 把一张 RGB565A8（先 w×h 个 RGB565，再 w×h 个透明度）按整体透明度 opa（0..255）叠到 dst 的 (x, y)。
 *  swap 为真时 dst 是大端，src 的颜色照常是小端。 */
void liq_blend_rgb565a8(uint16_t *dst, int stride, int x, int y, const uint8_t *src, int w, int h, int opa, bool swap);
