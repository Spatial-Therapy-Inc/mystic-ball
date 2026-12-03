#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ball.h"
#include "board.h"
#include "board_direct.h"
#include "cjk_font.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ink.h"
#include "layout.h"
#include "liquid.h"
#include "lvgl.h"
#include "mask.h"
#include "motes.h"
#include "slosh.h"
#include "sound.h"
#include "yaykit_app.h"
#include "yaykit_haptic.h"
#include "yaykit_motion.h"
#include "yk_apps.h"
#include "yk_hint.h"
#include "yk_round.h"
#include "yk_vc_view.h"

static const char *TAG = "mystic-ball";

#define W       466          // 整屏
#define CX      233          // 圆心
#define WIN_X   26           // 直接送屏时每帧送的方块：x、y 从 26 起，宽高 414（面板要偶数）
#define WIN_W   414
#define TXT_W   300          // 画字的画布（答案字以墨的中心为中心）
#define TXT_H   220
#define TXT_S   372          // 转过以后的方块：画布的对角线
#define TXT_MAXW 280         // 答案一行最宽（跟原型一样），两边给字自带的那圈光留地方
#define HINT_W  240          // 提示：两行 24 号
#define HINT_H  84
#define HINT_S  256
#define Q_W     280          // 问题：两行 22 号
#define Q_H     72
#define TOP_EDGE 56          // 手指按在这条以上：可能是系统下拉
#define CLIP    ((float)LIQ_R - 1.f)  // 颗粒、气泡只画在窗口圆里（外面是静止的玻璃边，画上去就一直留着）
#define PI_F    3.14159265f
#define DEG     (PI_F / 180.f)

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float clamp01(float v) { return clampf(v, 0, 1); }

// ---------------------------------------------------------------- 状态

typedef enum { INK_NONE, INK_RISE, INK_SHOWN, INK_SINK } ink_mode_t;

static ball_t s_ball;
static ink_times_t s_tm;
static ink_t s_ink;
static ink_pose_t s_pose, s_sink_from;   // s_pose 一直是液体里那团墨的样子（空着时全是 0）
static ink_mode_t s_mode;
static float s_ink_t, s_shown_t, s_sink_dur, s_ang_f;
static int s_ans_shown = -1, s_slot;      // 屏上是哪一句、用哪一套字
static slosh_config_t s_scfg;
static slosh_t s_slosh;
static motes_t s_motes;
static liq_frame_t s_lf;
static liq_ink_t s_lk;                    // 这一帧的墨（球任务填，两个核画的时候只读）
static float s_f1x, s_f1y, s_f2x, s_f2y, s_f3x, s_f3y, s_time, s_glow_pulse;
static float s_hint_a, s_hint_clock, s_invite_t, s_kick2, s_churn_acc, s_glug_gap, s_last_vx, s_last_vy;
static int s_hint_variant;
static bool s_english, s_flat;
static float s_upx = 0, s_upy = -1;
static char s_question[160];

// 颜色（都从主题色混出来，不写死）
static uint32_t s_edge, s_outer;
static uint8_t *s_noise;
static uint16_t s_lut_le[256], s_lut_be[256];

// 画面
static uint16_t *s_fb;          // 整屏一张，PSRAM
static uint8_t *s_grid[2];      // 液体格点的草稿纸，两个核各一张，内部 RAM
static mask_t s_ans[2][4];      // 答案字：两套（正在显示的、下一句），每套四档模糊
static volatile bool s_ans_ok[2];
static volatile int s_ans_idx[2] = {-1, -1};
static int s_ans_ox[2], s_ans_oy[2];   // 裁过以后那块在 TXT_S 方块里的左上角
static float s_ans_hw[2], s_ans_hh[2]; // 字块的半宽、半高（定住时在四周冒气泡）
static mask_t s_hint[2][3];     // 提示：长、短 × 三档模糊
static volatile bool s_hint_ok;
static int s_hint_ox[2], s_hint_oy[2];
static float s_hint_ang = 1e9f;
static mask_t s_q;              // 问题
static volatile bool s_q_ok;
static mask_t s_glass;          // 玻璃左上的高光
static int s_glass_x, s_glass_y;
static uint8_t *s_txt_raw;
static uint16_t *s_mtmp;

// LVGL
static lv_obj_t *s_scr, *s_img, *s_canvas;
static lv_draw_buf_t *s_cbuf;
static lv_image_dsc_t s_dsc;

// 任务、同步：直接送屏的任务不拿任务通知跟别人打招呼（送屏函数要用它），一律用信号量
static TaskHandle_t s_ball_task, s_half_task, s_prep_task;
static SemaphoreHandle_t s_half_go, s_half_done, s_refr, s_prep_go;
static volatile bool s_swap;                 // 这一帧的字节序：直接送屏是大端
static volatile int s_half_y0, s_half_y1;
static bool s_direct;                        // 正在直接送屏
static volatile int64_t s_last_present;      // 上一次直接送屏（看门狗用）
static volatile bool s_dog_bit;              // 看门狗收回过
static volatile bool s_lvgl_pending;
static int64_t s_top_hold_until;
static bool s_screen_on = true, s_keep_on, s_amp;
static bool s_woken_by_ui;                    // 屏是系统界面出来时我们亮的（界面收了，扣着的要再熄）
static volatile bool s_leaving;

// 输入（别的任务写，球任务读）
static volatile int s_key, s_tap, s_show = -1;
static volatile bool s_show_en, s_ask;
static int64_t s_last_input;
static int s_show_wait = -1, s_show_slot;
static lv_point_t s_press_at;
static int64_t s_press_us;

// 准备字的请求（球任务写，准备任务读）
static volatile int s_req_answer = -1, s_req_slot;
static volatile float s_req_ang;
static volatile bool s_req_hint, s_req_question;

// 自己判的「摇」：机身的线加速度够大、持续够久也算（姿态组件的判定要求更凶）
static float s_hot, s_calm;
static bool s_own_shake;
static ball_state_t s_prev_state = BALL_IDLE;
static const char *const STATE_NAMES[] = {"idle", "stir", "quiet", "rise", "shown", "sinking", "dark", "off", "question"};

// 统计
static float s_fps, s_render_ms, s_render_ema_us = 20000.f;  // 画一帧（两个核都好了）用多久，慢慢平均
static int s_frames;
static int64_t s_fps_t0, s_render_us;
static int s_rise_frames;            // 墨聚成字这一次画了几帧、花了多久画（聚完打一行）
static int64_t s_rise_t0, s_rise_render_us;

// ---------------------------------------------------------------- 画一帧

/** 在 lv[0..n−1] 几档模糊里取第 b 档（小数就在相邻两档之间交叉），叠到 (cx, cy) 为中心、边长 s 的方块里（遮罩是从这
 *  个方块里裁出来的，左上角在 (ox, oy)）。差不多正好一档时只读一张，省一半。 */
static void blend_levels(uint16_t *d, int ya, int h, mask_t *lv, int n, float b, int ox, int oy, float cx, float cy,
                         int s, uint32_t rgb, int opa, bool sw) {
    b = clampf(b, 0, (float)(n - 1));
    int i = (int)b;
    if (i >= n - 1) i = n - 2;
    float f = b - (float)i;
    const mask_t *a = &lv[i], *c = &lv[i + 1];
    if (f < .004f) c = NULL;
    else if (f > .996f) a = c, c = NULL;
    const int mx = (int)lroundf(cx - (float)s / 2.f) + ox, my = (int)lroundf(cy - (float)s / 2.f) + oy;
    mask_blend(d, W, 0, ya, W, h, a, c, f, mx, my, rgb, opa, sw);
}

/** 画整帧里的行 [ya, yb)：液体（连同那团墨）、玻璃高光、字后面的颗粒、字、前面的颗粒、气泡、提示、问题。 */
static void render_rows(int ya, int yb, uint8_t *grid) {
    const bool sw = s_swap;
    const int h = yb - ya;
    uint16_t *d = s_fb + ya * W;
    liq_render_smooth(s_noise, sw ? s_lut_be : s_lut_le, &s_lf, d, W, 0, ya, W, h, CX, CX, grid);
    mask_blend(d, W, 0, ya, W, h, &s_glass, NULL, 0, s_glass_x, s_glass_y, YK_CREAM, 255, sw);
    const float dx = s_slosh.dx, dy = s_slosh.dy;
    const bool ink = s_mode != INK_NONE;
    const float depth = ink ? s_pose.depth : 0;
    motes_draw(&s_motes, d, W, 0, ya, W, h, CX, CX, dx, dy, ink ? depth : 0, 1.01f, s_slosh.murk, YK_CREAM, sw, CLIP);
    if (ink) {
        // 字：每帧只平移、换模糊档、变透明；跟着液体晃，越深晃得越多（那团墨在液体里，跟字在同一个地方）
        const float follow = .3f + .6f * s_pose.depth;
        const float tx = (float)CX + s_pose.x + dx * follow, ty = (float)CX + s_pose.y + dy * follow;
        const int slot = s_slot;
        if (s_pose.text_a > .004f && s_ans_ok[slot] && s_ans_idx[slot] == s_ans_shown)
            blend_levels(d, ya, h, s_ans[slot], 4, s_pose.blur, s_ans_ox[slot], s_ans_oy[slot], tx, ty, TXT_S, YK_INK,
                         (int)(s_pose.text_a * 255.f + .5f), sw);
        motes_draw(&s_motes, d, W, 0, ya, W, h, CX, CX, dx, dy, 0, depth, s_slosh.murk, YK_CREAM, sw, CLIP);
    }
    bubbles_draw(&s_motes, d, W, 0, ya, W, h, CX, CX, dx, dy, s_flat, YK_CREAM, sw, CLIP);
    // 提示：在答案浮出来的地方，从深处由糊变清地浮上来，跟着液体晃，慢慢呼吸
    if (s_hint_a > .01f && s_hint_ok) {
        const float a = s_hint_a * (.8f + .2f * cosf(s_hint_clock * 2 * PI_F / 3.4f));
        const int v = s_hint_variant;
        const float hx = (float)CX + dx * .6f, hy = (float)CX - 4 + dy * .6f + (1 - s_hint_a) * 14.f;
        blend_levels(d, ya, h, s_hint[v], 3, (1 - s_hint_a) * 2, s_hint_ox[v], s_hint_oy[v], hx, hy, HINT_S, YK_INK,
                     (int)(a * 255.f + .5f), sw);
    }
    // 带着的问题：上方淡入，停一会儿，再沉进液体里
    if (s_ball.state == BALL_QUESTION && s_q_ok) {
        const float t = s_ball.t;
        const float a = t < .4f ? t / .4f : t < 1.8f ? 1 : 1 - (t - 1.8f) / .8f, sink = t < 1.8f ? 0 : (t - 1.8f) / .8f;
        if (a > .01f)
            mask_blend(d, W, 0, ya, W, h, &s_q, NULL, 0, (int)lroundf((float)CX - Q_W / 2.f + dx * .5f),
                       (int)lroundf(95.f - Q_H / 2.f + sink * sink * 26.f + dy * .5f), YK_INK2,
                       (int)(clamp01(a) * 255.f + .5f), sw);
    }
}

/** 一整帧：上半帧自己画，下半帧交给核 1，都好了才回。 */
static void render_frame(void) {
    s_half_y0 = CX, s_half_y1 = W;
    xSemaphoreGive(s_half_go);
    render_rows(0, CX, s_grid[0]);
    if (xSemaphoreTake(s_half_done, pdMS_TO_TICKS(500)) != pdTRUE) ESP_LOGW(TAG, "下半帧 0.5 秒没画完");
}

static void half_task(void *arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_half_go, portMAX_DELAY);
        render_rows(s_half_y0, s_half_y1, s_grid[1]);
        xSemaphoreGive(s_half_done);
    }
}

static void paint_rim(bool swap) {
    liq_paint_rim(s_fb, W, 0, 0, W, W, CX, CX, CX, s_edge, YK_PAPER, s_outer, 0, swap);
}

// ---------------------------------------------------------------- 送屏、切换、保险

static void present_direct(bool whole) {
    board_lock(-1);
    if (!s_leaving && board_direct_active()) {
        if (whole) board_direct_blit(s_fb, W, 0, 0, W, W);
        else board_direct_blit(s_fb + WIN_X * W + WIN_X, W, WIN_X, WIN_X, WIN_W, WIN_W);
        s_last_present = esp_timer_get_time();
    }
    board_unlock();
}

/** LVGL 那一路：标脏窗口那块，等 LVGL 画完（REFR_READY）才往帧缓冲里写下一帧。 */
static void present_lvgl(void) {
    board_lock(-1);
    xSemaphoreTake(s_refr, 0);
    s_lvgl_pending = true;
    const lv_area_t a = {WIN_X, WIN_X, WIN_X + WIN_W - 1, WIN_X + WIN_W - 1};
    lv_obj_invalidate_area(s_img, &a);
    board_unlock();
}

static void wait_lvgl(void) {
    if (!s_lvgl_pending) return;
    xSemaphoreTake(s_refr, pdMS_TO_TICKS(200));
    s_lvgl_pending = false;
}

static void on_refr_ready(lv_event_t *e) {
    (void)e;
    if (s_lvgl_pending) xSemaphoreGive(s_refr);
}

static void go_direct(void) {
    wait_lvgl();
    board_lock(-1);
    s_last_present = esp_timer_get_time();  // 不然切换（重画玻璃边和一整帧）的这几十毫秒里看门狗就把它收回去了
    const bool ok = !s_leaving && board_direct_begin() == ESP_OK;
    board_unlock();
    if (!ok) return;
    s_direct = true, s_swap = true;
    paint_rim(true);
    render_frame();
    present_direct(true);
}

/** 交回 LVGL：拿着锁（LVGL 这时画不了）把整屏换回小端再画一帧，然后结束直接送屏，LVGL 接着整屏重画。 */
static void go_lvgl(void) {
    board_lock(-1);
    s_swap = false;
    paint_rim(false);
    render_frame();
    if (board_direct_active()) board_direct_end();
    board_unlock();
    s_direct = false;
}

/** 看门狗（LVGL 计时器，拿着锁）：直接送屏时半秒没送过帧，自己收回，免得屏卡在没有系统界面的样子。 */
static void dog(lv_timer_t *t) {
    (void)t;
    if (board_direct_active() && esp_timer_get_time() - s_last_present > 500000) {
        board_direct_end();
        s_dog_bit = true;
        ESP_LOGW(TAG, "直接送屏半秒没动静，交回 LVGL");
    }
}

/** 应用环、「回到主屏幕说？」、应用码开着吗（只问这三样）。 */
static bool ui_open(void) {
    board_lock(-1);
    const bool open = yk_apps_is_open() || yk_apps_ask_is_open() || yk_vc_showing();
    board_unlock();
    return open;
}

/** 系统界面开着吗：应用环、「回到主屏幕说？」、应用码；手指按在顶边那一条也算（可能是下拉，3 秒内不直接送屏）。 */
static bool system_ui(int64_t now) {
    board_lock(-1);
    bool open = yk_apps_is_open() || yk_apps_ask_is_open() || yk_vc_showing();
    lv_indev_t *in = board_touch_indev();
    if (in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) {
        lv_point_t p;
        lv_indev_get_point(in, &p);
        if (p.y < TOP_EDGE) s_top_hold_until = now + 3000000;
    }
    board_unlock();
    return open || now < s_top_hold_until;
}

static void screen(bool on) {
    if (on == s_screen_on) return;
    if (!on && s_direct) go_lvgl();
    s_screen_on = on;
    board_lock(-1);
    if (on) board_display_wake(yk_app_brightness());
    else board_display_sleep();
    board_unlock();
    printf("MYSTIC_BALL_SCREEN %s\n", on ? "on" : "off");
}

// ---------------------------------------------------------------- 字：LVGL 画成遮罩，转向、模糊（准备任务，核 1）

static int measure(const char *text, int px, void *ctx) {
    (void)ctx;
    lv_point_t p;
    lv_text_get_size(&p, text, cjk_font_get(px), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return (int)p.x;
}

/** 在画布上画几行白字（居中），第一行的中线在画布中心往下 y0 处。拿着锁调。 */
static void canvas_text(char lines[][LAY_LINE_BYTES], int n, int px, int lh, float y0) {
    lv_canvas_fill_bg(s_canvas, lv_color_black(), LV_OPA_TRANSP);
    lv_layer_t layer;
    lv_canvas_init_layer(s_canvas, &layer);
    const lv_font_t *font = cjk_font_get(px);
    const int lhf = lv_font_get_line_height(font);
    for (int i = 0; i < n; i++) {
        lv_draw_label_dsc_t d;
        lv_draw_label_dsc_init(&d);
        d.text = lines[i];
        d.font = font;
        d.color = lv_color_white();
        d.opa = LV_OPA_COVER;
        d.align = LV_TEXT_ALIGN_CENTER;
        const int yc = TXT_H / 2 + (int)lroundf(y0 + (float)(i * lh));
        const lv_area_t a = {0, yc - lhf / 2, TXT_W - 1, yc - lhf / 2 + lhf - 1};
        lv_draw_label(&layer, &d, &a);
    }
    lv_canvas_finish_layer(s_canvas, &layer);
}

/** 从画布中心取 w×h 一块的透明度。拿着锁调。 */
static void canvas_alpha(uint8_t *dst, int w, int h) {
    const uint8_t *data = s_cbuf->data;
    const uint32_t stride = s_cbuf->header.stride;
    const int x0 = (TXT_W - w) / 2, y0 = (TXT_H - h) / 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) dst[y * w + x] = data[(uint32_t)(y0 + y) * stride + (uint32_t)(x0 + x) * 4 + 3];
}

/** 答案的字：四档模糊（0、2、4、9，跟原型一样），最糊那档就是一团有字形的亮。字自带一圈淡淡的光（原型里
 *  shadowBlur 14、一半透明）：最清楚那档 = 字 盖在 一半透明的糊字 上，后面几档从它糊出来。 */
/** 准备任务在核 1 上跟画下半帧的任务、喇叭任务抢时间：每做完一步让出一个节拍，空闲任务才轮得到（任务看门狗要它喂）。 */
static inline void yield_idle(void) { vTaskDelay(1); }

static void build_answer(int idx, int slot, float ang, bool en) {
    s_ans_ok[slot] = false;
    lay_result_t lay;
    board_lock(-1);
    lay_answer(ball_text(idx, en), !en, TXT_MAXW, measure, NULL, &lay);
    canvas_text(lay.lines, lay.n, lay.size, lay.lh, lay.y0);
    canvas_alpha(s_txt_raw, TXT_W, TXT_H);
    board_unlock();
    s_ans_hw[slot] = (float)lay.w / 2.f, s_ans_hh[slot] = (float)(lay.n * lay.lh) / 2.f;
    mask_t *lv = s_ans[slot];
    for (int i = 0; i < 4; i++) lv[i].w = lv[i].h = TXT_S;
    mask_t raw = {s_txt_raw, TXT_W, TXT_H};
    mask_rotate(&raw, ang, &lv[0]);
    yield_idle();
    mask_blur(&lv[0], &lv[3], 6, s_mtmp);
    yield_idle();
    for (int i = 0; i < TXT_S * TXT_S; i++) {
        const int a = lv[0].a[i], g = lv[3].a[i] >> 1;
        lv[0].a[i] = (uint8_t)(a + (g * (255 - a) + 127) / 255);
    }
    yield_idle();
    static const int radius[4] = {0, 2, 4, 9};
    for (int i = 1; i < 4; i++) mask_blur(&lv[0], &lv[i], radius[i], s_mtmp), yield_idle();
    int bx = 0, by = 0, bw = 1, bh = 1;
    if (!mask_bbox(&s_ans[slot][3], &bx, &by, &bw, &bh)) bx = by = 0, bw = bh = 1;
    for (int i = 0; i < 4; i++) mask_crop(&s_ans[slot][i], bx, by, bw, bh), yield_idle();
    s_ans_ox[slot] = bx, s_ans_oy[slot] = by;
    s_ans_idx[slot] = idx;
    s_ans_ok[slot] = true;
    if (!lay.fit) ESP_LOGW(TAG, "第 %d 句一行放不下（已用 20 号）", idx);
}

static void build_hints(float ang, bool en) {
    s_hint_ok = false;
    static char lines[2][LAY_LINE_BYTES];
    for (int v = 0; v < 2; v++) {
        const char *a = v ? (en ? "Give it a shake" : "摇一摇") : (en ? "Ask a question" : "想个问题");
        const char *b = v ? NULL : (en ? "then shake" : "摇一摇");
        snprintf(lines[0], LAY_LINE_BYTES, "%s", a);
        if (b) snprintf(lines[1], LAY_LINE_BYTES, "%s", b);
        const int n = b ? 2 : 1;
        board_lock(-1);
        canvas_text(lines, n, 24, 36, -(float)(n - 1) * 18.f);
        canvas_alpha(s_txt_raw, HINT_W, HINT_H);
        board_unlock();
        for (int i = 0; i < 3; i++) s_hint[v][i].w = s_hint[v][i].h = HINT_S;
        mask_t raw = {s_txt_raw, HINT_W, HINT_H};
        mask_rotate(&raw, ang, &s_hint[v][0]);
        yield_idle();
        mask_blur(&s_hint[v][0], &s_hint[v][1], 2, s_mtmp);
        yield_idle();
        mask_blur(&s_hint[v][0], &s_hint[v][2], 5, s_mtmp);
        yield_idle();
        int bx = 0, by = 0, bw = 1, bh = 1;
        if (!mask_bbox(&s_hint[v][2], &bx, &by, &bw, &bh)) bx = by = 0, bw = bh = 1;
        for (int i = 0; i < 3; i++) mask_crop(&s_hint[v][i], bx, by, bw, bh);
        s_hint_ox[v] = bx, s_hint_oy[v] = by;
    }
    s_hint_ok = true;
}

/** 问题折成最多两行（22 号，每行不超过 236 像素），太长的末尾加「…」。 */
static void build_question(void) {
    static char lines[2][LAY_LINE_BYTES];
    memset(lines, 0, sizeof(lines));
    board_lock(-1);
    int n = 0;
    const char *p = s_question;
    while (*p && n < 2) {
        size_t len = 0, best = 0;
        while (p[len]) {
            size_t l = 1;
            const unsigned char c = (unsigned char)p[len];
            if (c >= 0xF0) l = 4;
            else if (c >= 0xE0) l = 3;
            else if (c >= 0xC0) l = 2;
            if (len + l >= LAY_LINE_BYTES - 4) break;
            char tryl[LAY_LINE_BYTES];
            memcpy(tryl, p, len + l);
            tryl[len + l] = 0;
            if (measure(tryl, 22, NULL) > 236) break;
            len += l, best = len;
        }
        if (!best) break;
        memcpy(lines[n], p, best);
        lines[n][best] = 0;
        p += best, n++;
        while (*p == ' ') p++;
    }
    if (*p && n == 2) strncat(lines[1], "…", LAY_LINE_BYTES - strlen(lines[1]) - 1);
    if (n) {
        canvas_text(lines, n, 22, 30, -(float)(n - 1) * 15.f);
        canvas_alpha(s_q.a, Q_W, Q_H);
    }
    board_unlock();
    s_q_ok = n > 0;
}

static void prep_task(void *arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_prep_go, portMAX_DELAY);
        if (s_req_hint) s_req_hint = false, build_hints(s_hint_ang, s_english);
        if (s_req_question) s_req_question = false, build_question();
        const int idx = s_req_answer;
        if (idx >= 0) {
            s_req_answer = -1;
            build_answer(idx, s_req_slot, s_req_ang, s_english);
            if (s_req_answer >= 0) xSemaphoreGive(s_prep_go);  // 准备的时候又来了新的
        }
    }
}

static void request_answer(int idx, int slot, float ang) {
    s_ans_ok[slot] = false;
    s_req_slot = slot, s_req_ang = ang, s_req_answer = idx;
    xSemaphoreGive(s_prep_go);
}

/** 玻璃左上那道高光：几层由宽到窄的弧叠出来，再加一个亮点（原型里一样），预先画成遮罩。 */
static void build_glass(void) {
    const int x0 = 40, y0 = 40, w = 150, h = 150;
    s_glass = (mask_t){heap_caps_calloc(1, (size_t)w * h, MALLOC_CAP_SPIRAM), w, h};
    s_glass_x = x0, s_glass_y = y0;
    if (!s_glass.a) return;
    const float sx = CX + 172.f * cosf(-129.f * DEG), sy = CX + 172.f * sinf(-129.f * DEG);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float px = (float)(x0 + x) + .5f - CX, py = (float)(y0 + y) + .5f - CX;
            const float r = sqrtf(px * px + py * py), ang = atan2f(py, px) / DEG;  // -180..180，-90 是正上方
            float a = 0;
            if (ang > -164.f && ang < -108.f) {
                // 两头 6° 渐隐
                const float end = clamp01(fminf(ang + 164.f, -108.f - ang) / 6.f), dr = fabsf(r - 184.f);
                for (int i = 0; i < 6; i++)
                    if (dr < (16.f - 2.6f * (float)i) / 2.f) a += .016f + .011f * (float)i;
                a *= end;
            }
            const float ds = hypotf(px + CX - sx, py + CX - sy);
            if (ds < 11.f) a += .26f * (1 - ds / 11.f);
            s_glass.a[y * w + x] = (uint8_t)(clamp01(a) * 255.f + .5f);
        }
}

// ---------------------------------------------------------------- 朝向、玩法的输出

/** 答案和提示朝哪：平放朝着拿的人（拿不准就正着）；竖着按哪边朝上（按 90° 取整）。顺便记下气泡往哪漂。 */
static float orientation(void) {
    yk_motion_state_t st;
    yk_motion_state(&st);
    s_flat = st.flat;
    if (st.flat) {
        float a, c;
        if (yk_motion_holder(4000, &a, &c) && c > .3f) return (a - 180.f) * DEG;
        return 0;
    }
    if (st.upright) {
        const float up = roundf(st.up_angle / 90.f) * 90.f;
        s_upx = sinf(up * DEG), s_upy = -cosf(up * DEG);
        return up * DEG;
    }
    s_upx = 0, s_upy = -1;
    return 0;
}

/** 散开：字糊掉淡掉，墨松开往外流；那个音松开（快的散开就快停），一口往外散的气声。 */
static void start_sink(float dur) {
    if (s_mode == INK_NONE) return;
    s_sink_from = s_pose;
    s_mode = INK_SINK, s_ink_t = 0, s_sink_dur = dur > .05f ? dur : .05f;
    sound_ink_stop(dur < .5f);
    sound_disperse(dur);
}

/** 墨聚成字：液体里还没散完的转和收接着来（被打断时不跳）。 */
static void start_rise(void) {
    ink_init(&s_ink, &s_tm, esp_random(), s_pose.swirl, s_pose.pull, s_pose.mix);
    s_mode = INK_RISE, s_ink_t = 0;
    s_slot = 1 - s_slot;  // 准备好的那一套
    s_ans_shown = s_ball.answer;
    ink_at(&s_ink, 0, -1, &s_pose);
    sound_ink(s_tm.gather + s_tm.thicken, s_tm.form);
}

static void handle(ball_out_t o) {
    if (o.act & BALL_DO_SCREEN_OFF) screen(false);
    if (o.act & BALL_DO_SCREEN_ON) screen(true);
    if (o.act & BALL_DO_SILENCE) sound_silence();
    if (o.act & BALL_DO_CLEAR) s_mode = INK_NONE, s_pose = (ink_pose_t){0}, sound_ink_stop(true);
    if (o.act & BALL_DO_SINK) start_sink(o.sink_s);
    if (o.act & BALL_DO_PREPARE) {
        // 趁静的时候按最后的朝向把字画好，写进正在显示的那套以外的另一套
        s_ang_f = orientation();
        request_answer(s_ball.answer, 1 - s_slot, s_ang_f);
    }
    if (o.act & BALL_DO_RISE) start_rise();
    if (o.act & BALL_DO_CHURN) s_slosh.churn = .8f, s_churn_acc = 1;
}

static float rnd(float lo, float hi) { return lo + (hi - lo) * (float)(esp_random() % 1000) / 1000.f; }

/** 定住那一下：一个小气泡声接玻璃似的音（没有「咚」，墨没撞玻璃）、振一下、光一闪、字的四周冒几个小气泡、
 *  液体轻轻一晃。 */
static void on_set(void) {
    sound_drop();
    const ball_tone_t tone = s_ans_shown >= 0 ? ball_answers[s_ans_shown].tone : BALL_YES;
    sound_tone(tone == BALL_YES ? SND_YES : tone == BALL_MAYBE ? SND_MAYBE : SND_NO, .07f);
    static const uint16_t settle[3] = {35, 60, 20};  // 振一下、停一下、轻轻再一下
    yk_haptic_pattern(settle, 3);
    s_glow_pulse = 1;
    const float c = cosf(s_ang_f), s = sinf(s_ang_f);
    const float hw = s_ans_hw[s_slot] + 12.f, hh = s_ans_hh[s_slot] + 8.f;
    const float pts[4][2] = {{-hw, rnd(-hh, hh)}, {hw, rnd(-hh, hh)}, {rnd(-hw, hw), -hh}, {rnd(-hw, hw), hh}};
    for (int i = 0; i < 4; i++)
        motes_bubble(&s_motes, pts[i][0] * c - pts[i][1] * s, pts[i][0] * s + pts[i][1] * c, rnd(1.4f, 2.6f));
    const float a = rnd(0, 6.28f);
    slosh_kick(&s_slosh, cosf(a) * 20.f, sinf(a) * 20.f);
}

static int64_t s_buzz_at;
/** 轻点一下：两下之间至少隔 gap 秒，正在振就不叠。用户关了振动、电量低时组件自己不振。 */
static void buzz(int64_t now, float gap) {
    if (now - s_buzz_at < (int64_t)(gap * 1e6f) || yk_haptic_busy()) return;
    s_buzz_at = now;
    yk_haptic_play(YK_HAPTIC_TICK);
}

static void kick_random(float lo, float hi) {
    const float a = (float)(esp_random() % 628) / 100.f, v = lo + (hi - lo) * (float)(esp_random() % 1000) / 1000.f;
    slosh_kick(&s_slosh, cosf(a) * v, sinf(a) * v);
}

// ---------------------------------------------------------------- 每帧往前走

static void take_input(int64_t now) {
    yk_motion_event_t ev;
    while (yk_motion_take(&ev)) {
        ball_event_t be;
        switch (ev.kind) {
        case YK_MOTION_SHAKE_START: be = BALL_EV_SHAKE_START; break;
        case YK_MOTION_SHAKE_END: be = BALL_EV_SHAKE_END; break;
        case YK_MOTION_FACE_DOWN: be = BALL_EV_FACE_DOWN; break;
        case YK_MOTION_FACE_UP: be = BALL_EV_FACE_UP; break;
        case YK_MOTION_LIFT: be = BALL_EV_LIFT; break;
        default: continue;  // 以后还会加事件
        }
        printf("MYSTIC_BALL_MOTION kind=%d strength=%.2f\n", (int)ev.kind, ev.strength);
        s_last_input = now;
        handle(ball_event(&s_ball, be));
    }
    for (; s_key > 0; s_key--) s_last_input = now, handle(ball_event(&s_ball, BALL_EV_KEY));
    for (; s_tap > 0; s_tap--) {
        s_last_input = now;
        if (s_screen_on && s_ball.state != BALL_DARK) kick_random(150, 190), sound_glug(.6f), buzz(now, .08f);
        handle(ball_event(&s_ball, BALL_EV_TAP));
    }
    if (s_ask) s_ask = false, s_last_input = now, handle(ball_event(&s_ball, BALL_EV_TAP));
    // 开发命令：直接把第 n 句画出来（逐句截图核排版）
    const int show = s_show;
    if (show >= 0) {
        s_show = -1;
        if (s_english != s_show_en) s_english = s_show_en, s_req_hint = true;
        s_ang_f = orientation();
        s_show_slot = 1 - s_slot;
        s_show_wait = show;
        s_ball.answer = s_ball.last = show;
        request_answer(show, s_show_slot, s_ang_f);
    }
    if (s_show_wait >= 0 && s_ans_ok[s_show_slot] && s_ans_idx[s_show_slot] == s_show_wait) {
        ink_init(&s_ink, &s_tm, 1, 0, 0, 0);
        ink_at(&s_ink, 1e3f, 1e3f, &s_pose);
        s_mode = INK_SHOWN, s_shown_t = 0, s_slot = s_show_slot, s_ans_shown = s_show_wait;
        s_ball.state = BALL_SHOWN, s_ball.t = 0, s_ball.showing = true;
        s_show_wait = -1;
    }
}

static void step(float dt, int64_t now) {
    s_time += dt;
    handle(ball_tick(&s_ball, dt));
    // 墨聚成字
    if (s_mode == INK_RISE) {
        const float prev = s_ink_t;
        s_ink_t += dt;
        ink_at(&s_ink, s_ink_t, prev, &s_pose);
        if (s_pose.set) on_set();
        if (s_pose.phase == INK_DONE) s_mode = INK_SHOWN, s_shown_t = 0, handle(ball_event(&s_ball, BALL_EV_RISEN));
    } else if (s_mode == INK_SHOWN) {
        s_shown_t += dt;
        ink_hold(&s_pose, s_ink.dir, s_shown_t, dt);
    } else if (s_mode == INK_SINK) {
        s_ink_t += dt;
        const float u = s_ink_t / s_sink_dur;
        ink_disperse(&s_sink_from, s_ink.dir, u, &s_pose);
        if (u >= 1) s_mode = INK_NONE, handle(ball_event(&s_ball, BALL_EV_SUNK));
    }
    // 液体：机身的线加速度推着它晃
    yk_motion_state_t st;
    yk_motion_state(&st);
    const bool quiet = s_ball.state == BALL_DARK || s_ball.state == BALL_OFF;
    slosh_step(&s_slosh, &s_scfg, quiet ? 0 : st.now.lin[0], quiet ? 0 : st.now.lin[1], dt);
    // 自己判的「摇」：最近 0.25 秒线加速度的均方根过 0.45 g、持续 0.3 秒就算开始；低于 0.2 g 满 0.4 秒算停手。
    // 液体看着在翻，就算问了一次（姿态组件的判定要 3 个来回的强峰，轻轻摇常常不算）。
    const float acc = sqrtf(s_slosh.rms);
    if (acc > .45f) s_hot += dt, s_calm = 0;
    else s_hot = 0, s_calm = acc < .2f ? s_calm + dt : 0;
    if (!s_own_shake && s_hot > .3f && s_ball.state != BALL_STIR && s_ball.state != BALL_DARK &&
        s_ball.state != BALL_QUESTION) {
        s_own_shake = true, s_last_input = now;
        printf("MYSTIC_BALL_MOTION own_shake acc=%.2f\n", acc);
        handle(ball_event(&s_ball, BALL_EV_SHAKE_START));
    }
    if (s_own_shake && s_calm > .3f) {
        s_own_shake = false;
        if (s_ball.state == BALL_STIR) handle(ball_event(&s_ball, BALL_EV_SHAKE_END));
    }
    if (s_slosh.churn > 0 && (s_churn_acc += dt) > .17f) s_churn_acc = 0, kick_random(90, 150), sound_glug(.5f);
    // 空着、提示浮出来以后，每 6 秒液体自己晃一下招呼人摇（这一下不出声、不变浑）
    const int hint = ball_hint(&s_ball);
    if (hint && s_hint_a > .9f) {
        if ((s_invite_t += dt) > 6.f) s_invite_t = 0, s_slosh.vx += 110.f, s_kick2 = .24f, s_slosh.hush = 1.4f;
    } else {
        s_invite_t = 0;
    }
    if (s_kick2 > 0 && (s_kick2 -= dt) <= 0) s_slosh.vx -= 160.f;
    // 浑浊的两层噪声、墨的那层往前漂；漂过一个纹理周期就绕回来，免得浮点数越漂越不准
    const float speed = sqrtf(s_slosh.vx * s_slosh.vx + s_slosh.vy * s_slosh.vy), e = s_slosh.energy;
    s_f1x = fmodf(s_f1x + 3.2f * dt, 435.2f), s_f1y = fmodf(s_f1y + 1.2f * dt, 435.2f);
    s_f2x = fmodf(s_f2x + (-2.2f - s_slosh.vy * 1.1f + e * 70.f * cosf(s_time * 2.3f)) * dt, 217.6f);
    s_f2y = fmodf(s_f2y + (1.6f + s_slosh.vx * 1.1f + e * 70.f * sinf(s_time * 1.7f)) * dt, 217.6f);
    s_f3x = fmodf(s_f3x - 2.6f * dt, 147.2f), s_f3y = fmodf(s_f3y + 1.9f * dt, 147.2f);
    // 那团墨（跟着液体晃，越深晃得越多）；定住时那一闪也在那里。墨散完了就不画（省得每个格点多算）
    s_glow_pulse *= expf(-dt / .4f);
    const float follow = .3f + .6f * s_pose.depth;
    const float ix = s_pose.x + s_slosh.dx * follow, iy = s_pose.y + s_slosh.dy * follow;
    const bool inky = s_pose.a > .002f || s_pose.mix > .002f;
    if (inky) liq_ink_prepare(&s_lk, ix, iy, s_pose.a, s_pose.sig, s_pose.pull, s_pose.swirl, s_pose.mix);
    s_lf = (liq_frame_t){.dx = s_slosh.dx, .dy = s_slosh.dy, .f1x = s_f1x, .f1y = s_f1y, .f2x = s_f2x, .f2y = s_f2y,
                         .amp = slosh_amp(&s_slosh, &s_scfg), .glow = s_mode != INK_NONE ? s_glow_pulse * .2f : 0,
                         .gx = ix, .gy = iy, .ink = inky ? &s_lk : NULL, .f3x = s_f3x, .f3y = s_f3y};
    // 颗粒、气泡；气泡破了偶尔「噗」一声
    const bool stirring = s_ball.state == BALL_STIR || s_slosh.churn > 0;
    const int pops = motes_step(&s_motes, dt, e, s_slosh.dx, s_slosh.dy, stirring, quiet, s_flat, s_upx, s_upy);
    if (pops && (esp_random() & 1)) sound_pip();
    // 声音：哗啦跟着力度和流速；液体换向时一声「咕」
    sound_slosh(s_slosh.hush > 0 ? 0 : e, s_slosh.hush > 0 ? 0 : speed);
    s_glug_gap += dt;
    if (!quiet && s_slosh.hush <= 0 && speed > 70.f && s_slosh.vx * s_last_vx + s_slosh.vy * s_last_vy < 0 &&
        s_glug_gap > .11f)
    {
        sound_glug(clamp01(speed / 260.f) < .2f ? .2f : clamp01(speed / 260.f)), s_glug_gap = 0;
        // 摇着时液体每次换向轻点一下，像手里真有水在撞（摇得轻时不振）
        if (s_ball.state == BALL_STIR && e > .25f) buzz(now, .15f);
    }
    s_last_vx = s_slosh.vx, s_last_vy = s_slosh.vy;
    // 提示：从深处浮上来（0.9 秒），一摇就被搅散（0.18 秒）；朝向变了就重画
    if (hint) s_hint_variant = hint == 2 ? 1 : 0;
    s_hint_a += ((hint ? 1.f : 0.f) - s_hint_a) * fminf(1, dt / (hint ? .9f : .18f));
    if (s_hint_a < .02f) {
        s_hint_clock = 0;
        if (s_ball.state == BALL_IDLE && s_hint_ok) {
            const float ang = orientation();
            if (fabsf(ang - s_hint_ang) > .3f) s_hint_ang = ang, s_req_hint = true, xSemaphoreGive(s_prep_go);
        }
    } else {
        s_hint_clock += dt;
    }
    // 状态变了打一行；回到空着时重新开始计息屏（不然答案一沉下去屏就熄了）
    if (s_ball.state != s_prev_state) {
        printf("MYSTIC_BALL_STATE %s\n", STATE_NAMES[s_ball.state]);
        if (s_ball.state == BALL_IDLE) s_last_input = now;
        s_prev_state = s_ball.state;
    }
    // 亮屏：摇着到浮出时一直亮（审核 F-07），平时照共享的息屏时间走；离开时（s_leaving）一定是关的，
    // 离开那一刻球任务正好在算这一步也不会又把它开起来
    const bool keep = !s_leaving && ball_keep_screen_on(&s_ball);
    if (keep != s_keep_on) s_keep_on = keep, yk_app_keep_screen_on(keep);
    const int off_s = yk_app_screen_off_s();
    if (s_ball.state == BALL_IDLE && off_s > 0 && now - s_last_input > (int64_t)off_s * 1000000)
        handle(ball_event(&s_ball, BALL_EV_KEY));
    // 功放：摇着到浮出时一直开着，声音不用等它热起来
    const bool amp = s_ball.state == BALL_STIR || s_ball.state == BALL_QUIET || s_ball.state == BALL_RISE;
    if (amp != s_amp) s_amp = amp, sound_hold_amp(amp);
}

// ---------------------------------------------------------------- 主循环

static bool want_direct(int64_t now) {
    const ball_state_t st = s_ball.state;
    const bool active = st == BALL_STIR || st == BALL_QUIET || st == BALL_RISE || s_mode == INK_RISE;
    if (!active) s_dog_bit = false;  // 看门狗收回过的，这一轮不再直接送屏
    return active && s_screen_on && !s_leaving && !s_dog_bit && !system_ui(now);
}

static void ball_task(void *arg) {
    (void)arg;
    int64_t last = esp_timer_get_time();
    s_fps_t0 = last;
    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        const float dt = clampf((float)(t0 - last) / 1e6f, .001f, .05f);
        last = t0;
        if (s_leaving) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        take_input(t0);
        step(dt, t0);
        if (!s_screen_on) {
            // 熄屏时双击侧键（或按住）：系统界面画出来了，面板还黑着——设计规范第 6 节：双击亮屏并打开应用环。
            // 息屏（短按、闲着熄的）就当「拿起」亮屏回到空着；扣着熄的只亮屏，界面收了再熄。
            if (ui_open()) {
                s_last_input = t0;
                if (s_ball.state == BALL_OFF) handle(ball_event(&s_ball, BALL_EV_LIFT));
                else screen(true), s_woken_by_ui = true;
            }
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        if (s_woken_by_ui && !ui_open()) {
            s_woken_by_ui = false;
            if (s_ball.state == BALL_DARK) screen(false);
        }
        const bool direct = want_direct(t0);
        if (s_direct && !board_direct_active()) go_lvgl();  // 看门狗收回过：整屏换回小端
        if (direct && !s_direct) go_direct();
        else if (!direct && s_direct) go_lvgl();
        int64_t r0, r1;
        if (s_direct) {
            r0 = esp_timer_get_time(), render_frame(), r1 = esp_timer_get_time();
            present_direct(false);
        } else {
            wait_lvgl();
            r0 = esp_timer_get_time(), render_frame(), r1 = esp_timer_get_time();
            present_lvgl();
        }
        s_render_us += r1 - r0;
        s_render_ema_us += ((float)(r1 - r0) - s_render_ema_us) * .1f;
        if (s_mode == INK_RISE) {
            if (!s_rise_frames) s_rise_t0 = t0, s_rise_render_us = 0;
            s_rise_frames++, s_rise_render_us += r1 - r0;
        } else if (s_rise_frames) {
            // 一次聚完：这几秒的帧数和每帧画多久（不含送屏）
            printf("MYSTIC_BALL_RISE fps=%.1f render_ms=%.1f frames=%d\n",
                   (float)s_rise_frames * 1e6f / (float)(t0 - s_rise_t0 + 1),
                   (float)s_rise_render_us / 1000.f / (float)s_rise_frames, s_rise_frames);
            s_rise_frames = 0;
        }
        s_frames++;
        if (t0 - s_fps_t0 >= 1000000) {
            s_fps = (float)s_frames * 1e6f / (float)(t0 - s_fps_t0);
            s_render_ms = (float)s_render_us / 1000.f / (float)s_frames;
            s_frames = 0, s_fps_t0 = t0, s_render_us = 0;
        }
        // 直接送屏最多 30 帧，LVGL 那一路 15 帧（空着和出了答案时不用那么快，省电）。
        // 画一帧要 30 毫秒时，核 1 上画下半帧的任务加喇叭任务几乎占满，空闲任务一直轮不到，任务看门狗 5 秒就响
        // （真机测试 2026-12-01）：每帧的间隔至少是画一帧用时的 1.7 倍（核 1 留四成空闲），30 毫秒画不完就 20 帧；
        // 两个核每帧至少歇 8 毫秒。
        int64_t period = s_direct ? 33000 : 66000;
        const int64_t need = (int64_t)(s_render_ema_us * 1.7f);
        if (need > period) period = need;
        const int64_t spent = esp_timer_get_time() - t0;
        const int64_t rest = period - spent;
        vTaskDelay(pdMS_TO_TICKS(rest > 8000 ? rest / 1000 : 8));
    }
}

/** 屏幕上点一下：按下和抬起在 10 像素以内、不到 1.5 秒；顶边那一条归系统下拉。 */
static void on_touch(lv_event_t *e) {
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        s_press_at = p, s_press_us = esp_timer_get_time();
    } else if (s_press_at.y >= TOP_EDGE && LV_ABS(p.x - s_press_at.x) <= 10 && LV_ABS(p.y - s_press_at.y) <= 10 &&
               esp_timer_get_time() - s_press_us < 1500000) {
        s_tap++;
    }
}

// ---------------------------------------------------------------- 对外

static mask_t alloc_mask(int w, int h) {
    return (mask_t){heap_caps_calloc(1, (size_t)w * h, MALLOC_CAP_SPIRAM), w, h};
}

void ui_start(const char *question, bool reveal_now, int last_answer) {
    s_english = yk_app_english();
    // 颜色：液体从黑压到鼠尾草（design/plan.md 3.1）
    const uint32_t stops[4] = {0x000000, liq_mix(0x000000, YK_SAGE, .10f), liq_mix(YK_PAPER, YK_SAGE, .18f),
                               liq_mix(YK_PANEL, YK_SAGE, .45f)};
    const float at[4] = {0, .35f, .7f, 1};
    liq_make_lut(s_lut_le, stops, at, 4, false);
    liq_make_lut(s_lut_be, stops, at, 4, true);
    s_edge = liq_mix(YK_PAPER, YK_INK3, .22f), s_outer = liq_mix(YK_PAPER, 0x000000, .6f);
    // 内存：整屏、字的遮罩在 PSRAM；噪声表、格点草稿纸在内部 RAM（取得勤）
    s_noise = heap_caps_malloc(LIQ_NOISE * LIQ_NOISE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_fb = heap_caps_malloc((size_t)W * W * 2, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < 2; i++) s_grid[i] = heap_caps_malloc(LIQ_GRID_BYTES(W, W), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 4; i++) s_ans[k][i] = alloc_mask(TXT_S, TXT_S);
    for (int v = 0; v < 2; v++)
        for (int i = 0; i < 3; i++) s_hint[v][i] = alloc_mask(HINT_S, HINT_S);
    s_q = alloc_mask(Q_W, Q_H);
    s_txt_raw = heap_caps_malloc((size_t)TXT_W * TXT_H, MALLOC_CAP_SPIRAM);
    s_mtmp = heap_caps_malloc((size_t)TXT_S * TXT_S * 2, MALLOC_CAP_SPIRAM);
    if (!s_noise || !s_fb || !s_grid[0] || !s_grid[1] || !s_txt_raw || !s_mtmp || !s_q.a) {
        ESP_LOGE(TAG, "内存不够，画面起不来");
        return;
    }
    // 信号量要最先建：下面处理启动记录（ball_launch → 出答案 → request_answer）会马上 xSemaphoreGive(s_prep_go)，
    // 它还是空指针就在 queue.c 里 assert 崩了（真机测试 2026-12-02 退回：一打开就崩）
    s_half_go = xSemaphoreCreateBinary(), s_half_done = xSemaphoreCreateBinary();
    s_refr = xSemaphoreCreateBinary(), s_prep_go = xSemaphoreCreateBinary();
    if (!s_half_go || !s_half_done || !s_refr || !s_prep_go) {
        ESP_LOGE(TAG, "信号量建不起来，画面起不来");
        return;
    }
    liq_make_noise(s_noise, 11);
    build_glass();
    // 玩法、浮出、液体、颗粒
    ball_config_t bc;
    ball_config_default(&bc);
    ball_init(&s_ball, &bc, esp_random(), last_answer);
    ink_times_default(&s_tm);
    slosh_config_default(&s_scfg);
    slosh_init(&s_slosh);
    motes_init(&s_motes, 24, (float)LIQ_R - 16.f, esp_random());
    if (question && question[0]) snprintf(s_question, sizeof(s_question), "%s", question);
    handle(ball_launch(&s_ball, s_question[0] != 0, reveal_now));
    s_last_input = esp_timer_get_time();
    // 任务（信号量在前面已经建好）
    xTaskCreatePinnedToCore(half_task, "ball_half", 4096, NULL, 5, &s_half_task, 1);
    // 第一帧（小端，经 LVGL），画好再亮屏
    s_swap = false;
    paint_rim(false);
    s_lf = (liq_frame_t){.amp = slosh_amp(&s_slosh, &s_scfg)};
    render_frame();
    board_lock(-1);
    s_scr = lv_obj_create(NULL);
    lv_obj_set_scrollable(s_scr, false);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);
    lv_obj_set_style_border_width(s_scr, 0, 0);
    s_dsc = (lv_image_dsc_t){0};
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = W, s_dsc.header.h = W, s_dsc.header.stride = W * 2;
    s_dsc.data_size = (uint32_t)W * W * 2;
    s_dsc.data = (const uint8_t *)s_fb;
    s_img = lv_image_create(s_scr);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_set_pos(s_img, 0, 0);
    lv_obj_set_clickable(s_img, false);
    lv_obj_add_event_cb(s_scr, on_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_scr, on_touch, LV_EVENT_CLICKED, NULL);
    s_cbuf = lv_draw_buf_create(TXT_W, TXT_H, LV_COLOR_FORMAT_ARGB8888, 0);
    s_canvas = lv_canvas_create(s_scr);
    lv_canvas_set_draw_buf(s_canvas, s_cbuf);
    lv_obj_set_hidden(s_canvas, true);
    lv_display_add_event_cb(lv_display_get_default(), on_refr_ready, LV_EVENT_REFR_READY, NULL);
    lv_timer_create(dog, 100, NULL);
    lv_screen_load(s_scr);
    lv_refr_now(NULL);
    board_brightness_set(yk_app_brightness());
    // 第一次进来：箭头指着侧键「双击：应用和回家」
    if (yk_hint_should(YK_HINT_APPS)) yk_hint_show(s_scr, YK_HINT_APPS, NULL);
    board_unlock();
    // 提示、问题的字交给准备任务
    s_hint_ang = orientation();
    s_req_hint = true, s_req_question = s_question[0] != 0;
    // 准备字的任务要等 LVGL 画布建好才能起（上面处理启动记录时 s_prep_go 可能已经有信号，任务一起来就会去画字）；
    // 优先级比画下半帧的任务低，别占满核 1
    xTaskCreatePinnedToCore(prep_task, "ball_prep", 8192, NULL, 1, &s_prep_task, 1);
    xSemaphoreGive(s_prep_go);
    xTaskCreatePinnedToCore(ball_task, "ball", 8192, NULL, 5, &s_ball_task, 0);
}

void ui_key(void) { s_key++; }

void ui_leave(int *asks, int *last) {
    s_leaving = true;
    sound_silence();
    yk_haptic_stop();
    // 摇着、静着、浮出、问题显示时开着的常亮，离开时要关掉（审核 F-07：亮屏在结束、出错、离开时都关）
    if (s_keep_on) s_keep_on = false, yk_app_keep_screen_on(false);
    if (s_direct) go_lvgl();
    *asks = s_ball.asks, *last = s_ball.last;
}

size_t ui_result(char *buf, size_t size) { return ball_result(&s_ball, s_english, s_question[0] ? s_question : NULL, buf, size); }

void ui_show(int i, bool english) {
    if (i < 0 || i >= BALL_ANSWERS) return;
    s_show_en = english;
    s_show = i;
}

void ui_ask(void) { s_ask = true; }

void ui_status(cJSON *reply) {
    cJSON_AddStringToObject(reply, "state", STATE_NAMES[s_ball.state]);
    cJSON_AddNumberToObject(reply, "asks", s_ball.asks);
    cJSON_AddNumberToObject(reply, "answer", s_ball.last);
    cJSON_AddStringToObject(reply, "text", ball_text(s_ball.last, s_english));
    cJSON_AddBoolToObject(reply, "direct", s_direct);
    cJSON_AddNumberToObject(reply, "fps", (int)(s_fps * 10.f + .5f) / 10.0);
    cJSON_AddNumberToObject(reply, "render_ms", (int)(s_render_ms * 10.f + .5f) / 10.0);
    cJSON_AddBoolToObject(reply, "ink", s_lf.ink != NULL);
    cJSON_AddBoolToObject(reply, "motion", yk_motion_running());
    cJSON_AddNumberToObject(reply, "accel", (int)(sqrtf(s_slosh.rms) * 100.f + .5f) / 100.0);
}
