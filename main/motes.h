// 液体里的颗粒和气泡（design/plan.md 3.1）：怎么动、怎么画。纯 C，主机测试见 test/test_motes.c。
// 坐标都是全分辨率、相对窗口圆心。画的时候跟液体一样只写一块矩形（真机两个核各画半帧）。
//  - 颗粒分远近：z 0 在玻璃边上（大、糊、视差大），1 最深（小、暗）。比字深的画在字后面，浅的画在前面。
//  - 气泡朝「上」走：竖着拿时往屏幕上方漂，平放时朝人浮上来、越来越大，贴着玻璃破掉，破的时候一圈散开。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MOTES_MAX   40  // 设计规范：粒子同时不超过 40
#define BUBBLES_MAX 14

typedef struct {
    float x, y, z, vx, vy, fade;
} mote_t;

typedef struct {
    float x, y, z, r, t, w, sp;
    bool alive;
} bubble_t;

typedef struct {
    float x, y, r, t;
    bool alive;
} pop_t;

typedef struct {
    int n;
    mote_t m[MOTES_MAX];
    bubble_t b[BUBBLES_MAX];
    pop_t p[BUBBLES_MAX];
    float window;      // 颗粒走出这个半径就从别处重新出来
    float bubble_acc, idle_bubble;
    uint32_t rng;
} motes_t;

void motes_init(motes_t *m, int n, float window, uint32_t seed);
/** 走 dt 秒。energy 0..1 是摇得多凶；(dx, dy) 液体位移；stirring：摇着或在翻搅（多冒泡）；quiet：扣着、息屏（不冒）；
 *  flat 平放；(upx, upy) 竖着拿时屏幕上的「上」（单位向量）。回这一步破了几个气泡（给声音用）。 */
int motes_step(motes_t *m, float dt, float energy, float dx, float dy, bool stirring, bool quiet, bool flat, float upx,
               float upy);
/** 在 (x, y) 冒一个半径 r 的气泡（字定住时从四周冒）。 */
void motes_bubble(motes_t *m, float x, float y, float r);

/** 画颗粒：只画 z 在 [zmin, zmax) 的；murk 越浑，深处的越看不见。cream 是 0xRRGGBB。矩形约定同 liquid.h。
 *  clip：只写离 (cx, cy) 不超过这个半径的像素（窗口外是静止的玻璃边，画上去就一直留着）。 */
void motes_draw(const motes_t *m, uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, float dx,
                float dy, float zmin, float zmax, float murk, uint32_t cream, bool swap, float clip);
/** 画气泡和破掉的那一圈；clip 同上。 */
void bubbles_draw(const motes_t *m, uint16_t *dst, int stride, int x0, int y0, int w, int h, int cx, int cy, float dx,
                  float dy, bool flat, uint32_t cream, bool swap, float clip);
