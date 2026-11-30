// 答案球的液体：可平铺的噪声纹理、颜色表、半分辨率着色、玻璃边、距离场三角。纯 C，不依赖 ESP-IDF，
// 主机测试见 test/test_liquid.c。画法和 design/prototype.html 一样：液体每 2×2 个像素算一次，两层噪声叠起来，
// 加上中间透光、三角背后的光，查颜色表。
//
// 「矩形」的约定：dst 是一块矩形的左上角，这块矩形在整帧里从 (x0, y0) 开始，每行 stride 个像素；
// 圆心 (cx, cy) 用整帧的坐标。这样同一个函数既能画整帧，也能只画一条（真机上一条条算进内部 RAM 再送屏）。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LIQ_NOISE 128  // 噪声纹理的边长，可平铺
#define LIQ_R     206  // 液体窗口的半径（全分辨率像素）
#define LIQ_SEAM  4    // 玻璃边往窗口里多画几圈像素，盖住液体按 2×2 画留下的缝

// 一帧的参数，坐标都是全分辨率、相对窗口圆心
typedef struct {
    float dx, dy;     // 液体相对机身的位移（惯性）
    float f1x, f1y;   // 第一层噪声的漂移
    float f2x, f2y;   // 第二层噪声（旋转过、更细）的漂移
    float amp;        // 浑浊的幅度：0.06 静着，摇起来到 0.6 左右
    float glow;       // 三角背后的光，0 没有
    float gx, gy;     // 光的中心
} liq_frame_t;

/** 0xRRGGBB 按 t 混合（t 在 0..1）。 */
uint32_t liq_mix(uint32_t a, uint32_t b, float t);
/** 0xRRGGBB 换成 RGB565；swap 为真时高低字节对调（面板要的大端）。 */
uint16_t liq_rgb565(uint32_t rgb, bool swap);
/** 生成可平铺的噪声（LIQ_NOISE × LIQ_NOISE，四层，拉伸到 0..255）。种子一样结果就一样。 */
void liq_make_noise(uint8_t *noise, uint32_t seed);
/** 颜色表：n 个色标（at 从 0 升到 1），线性插值成 256 档。 */
void liq_make_lut(uint16_t *lut, const uint32_t *rgb, const float *at, int n, bool swap);

/** 液体：只写圆里、行在 [y0, y1) 里的像素，每 2×2 一个值。矩形要横着盖住这几行的整条弦。 */
void liq_render_rect(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride,
                     int x0, int y0, int y1, int cx, int cy);
/** 整帧：liq_render_rect 从 (0, 0) 起、不限行。 */
void liq_render(const uint8_t *noise, const uint16_t *lut, const liq_frame_t *f, uint16_t *dst, int stride, int cx,
                int cy);
/** 玻璃边：矩形 w×h 里 r ≥ LIQ_R − LIQ_SEAM 的像素；到 rim_out 为止从 edge 过渡到 paper 再到 outer，再往外是
 *  outside。圆里面整段跳过，只画一条时很快。 */
void liq_paint_rim(uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, int rim_out, uint32_t edge,
                   uint32_t paper, uint32_t outer, uint32_t outside, bool swap);
/** 尖朝下的等边三角（外接圆半径 rc，圆心 (tx, ty)，顺时针转 ang 弧度），按到边的距离给透明度：soft 越大边越糊。
 *  脸上从 top 到 bot 竖着渐变（跟着三角转），整体透明度 opa（0..255），叠进矩形 w×h。 */
void liq_tri_rect(uint16_t *dst, int stride, int x0, int y0, int w, int h, float tx, float ty, float rc, float ang,
                  float soft, uint32_t top, uint32_t bot, int opa, bool swap);
/** 把一张 RGB565A8（先 w×h 个 RGB565，再 w×h 个透明度）按整体透明度 opa（0..255）叠到 dst 的 (x, y)。
 *  swap 为真时 dst 是大端，src 的颜色照常是小端。 */
void liq_blend_rgb565a8(uint16_t *dst, int stride, int x, int y, const uint8_t *src, int w, int h, int opa, bool swap);
