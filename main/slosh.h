// 液体的惯性和浑浊（design/plan.md 3.1）。纯 C，主机测试见 test/test_slosh.c。
// 液体里的东西挂在一个带阻尼的弹簧上，被机身的线加速度推：晃一下，里面晚半拍才跟上，冲过头一点再慢慢停。
// 摇得越凶越浑，停手以后按 clear_time 慢慢澄清。加速度用姿态组件给的线加速度（已去掉重力，单位 g，屏幕坐标：
// x 向右、y 向下）。原型里调出来的数直接用：px_per_g 和原型的 G_PX 一样，所以手感一样。
#pragma once

typedef struct {
    float period;      // 晃一来回多少秒
    float damping;     // 阻尼比，越大越稠
    float couple;      // 里面跟着机身晃的程度
    float px_per_g;    // 1 g 折成多少像素每秒平方
    float max_disp;    // 液体最多偏多少像素
    float clear_time;  // 停手以后多久澄清（秒）
    float murk_max;    // 摇起来最浑时的浑浊幅度
} slosh_config_t;

typedef struct {
    float dx, dy;   // 液体相对机身的位移（像素），交给 liq_frame_t
    float vx, vy;   // 速度（像素每秒）
    float rms;      // 最近 0.25 秒线加速度的均方（g²）
    float energy;   // 0..1，摇得多凶：给浑浊、声音、颗粒用
    float murk;     // 0..1，现在多浑
    float churn;    // 还要自己翻搅多久（秒）：带着问题打开、直接出答案时
    float hush;     // 还有多久不算液体自己的流速（秒）：空着时招呼人摇的那一晃，不让它变浑
} slosh_t;

void slosh_config_default(slosh_config_t *c);
void slosh_init(slosh_t *s);
/** 走 dt 秒；ax、ay 是这段时间里机身的线加速度（g）。里面按 4 毫秒一小步算，dt 大也稳。 */
void slosh_step(slosh_t *s, const slosh_config_t *c, float ax, float ay, float dt);
/** 点一下：给液体一个速度（像素每秒），也浑一点。 */
void slosh_kick(slosh_t *s, float vx, float vy);
/** 给液体着色用的浑浊幅度（liq_frame_t.amp）。 */
float slosh_amp(const slosh_t *s, const slosh_config_t *c);
