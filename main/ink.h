// 墨聚成字的时间线（design/plan.md 3.2，和原型 mystic-ball-design/prototype.html 的 inkRiseCompute 一样）：
// 聚拢 → 聚浓 → 凝成字 → 定住；答案在屏上时慢慢转着呼吸；散开。纯 C，主机测试见 test/test_ink.c。
// 液体被收紧、转过的纹理不倒着转回去（看得出来）：散开时一边往外流，一边淡回平常的液体（mix 到 0），淡完了转和收
// 才归零，那时已经看不见了。
// 给一个时刻，算出液体里那团墨（多浓、多大、取纹理的坐标往中心收了多少、绕中心转了多少、在哪）和字（多透明、多糊）。
// 字的遮罩每帧只平移、换模糊档、变透明，不缩放、不转（真机上省时间）；「聚」全靠液体自己。
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float gather, thicken, form, set;  // 聚拢、聚浓、凝成字、定住各多久（秒）
} ink_times_t;

typedef enum { INK_GATHER, INK_THICKEN, INK_FORM, INK_SET, INK_DONE } ink_phase_t;

typedef struct {
    ink_phase_t phase;
    // 液体里那团墨（liq_ink_prepare 用）
    float a;       // 多浓（加到液体亮度上），0 没有
    float sig;     // 多大：亮度按 exp(−d²/sig²) 往外淡（像素）
    float pull;    // 取纹理的坐标往中心收了多少：0 没收，0.95 收得很紧
    float swirl;   // 绕中心转了多少（弧度，带方向）
    float mix;     // 收过、转过的纹理露出多少：1 全是，0 就是平常的液体（转和收看不见）
    float x, y;    // 墨和字的中心，相对窗口圆心（像素），还没算液体的晃
    // 字
    float text_a;  // 透明度 0..1
    float blur;    // 模糊档 0..3（0 最清楚）
    float depth;   // 1 最深、0 贴着玻璃：颗粒按它分前后，也决定跟着液体晃多少
    bool set;      // 这一步刚定住（只在跨进「定住」的那一步为真）：放声音、振一下、冒气泡
} ink_pose_t;

typedef struct {
    ink_times_t tm;
    float p0x, p0y;  // 一开始偏在哪
    float dvx, dvy;  // 聚拢那段慢慢漂多少
    float dir;       // 往哪边转：1 顺时针，−1 逆时针
    float sw0, pu0, mi0;  // 开始时液体里还没散完的转、收、露出多少（上一次被打断），接着来，不跳
} ink_t;

void ink_times_default(ink_times_t *tm);
float ink_total(const ink_times_t *tm);
/** 开始一次：rnd 决定偏在哪、往哪边转（还在转着的就接着往那边转）；swirl0、pull0、mix0 是这时液体里还剩的。 */
void ink_init(ink_t *r, const ink_times_t *tm, uint32_t rnd, float swirl0, float pull0, float mix0);
/** t 时刻的样子；prev_t 是上一步的时刻（第一步传负数），用来判断这一步是不是刚定住。 */
void ink_at(const ink_t *r, float t, float prev_t, ink_pose_t *out);
/** 答案在屏上：那团墨慢慢呼吸（3.4 秒一次），慢慢接着转（每秒 0.12 弧度，转到 6 弧度为止）。t 是在屏上多久了。 */
void ink_hold(ink_pose_t *p, float dir, float t, float dt);
/** 散开：从 from 开始，u 从 0 到 1；字糊掉、淡掉，墨松开（纹理往外流）、摊开，一边还接着往 dir 转，
 *  收过转过的纹理淡回平常的液体；u = 1 时什么都归零。 */
void ink_disperse(const ink_pose_t *from, float dir, float u, ink_pose_t *out);
