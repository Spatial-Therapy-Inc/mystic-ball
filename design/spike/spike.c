#include "spike.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "board_direct.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "liquid.h"
#include "yk_round.h"

#define W       466
#define CX      233
#define DW      414  // 直接送屏的方块：x、y 从 26 起，宽高 414（面板要偶数）
#define DX      26
#define TRI_W   340
#define TRI_H   300
#define SCENE_S 8

typedef enum {
    SC_LIQUID, SC_LIQUID_TRI, SC_TRI_ONLY, SC_DIRECT, SC_PIPE, SC_BAND, SC_DIRECT2, SC_BAND2, SC_COUNT
} scene_t;
static const char *const NAMES[SC_COUNT] = {"liquid", "liquid+tri", "tri-only", "direct", "pipeline", "band",
                                            "direct2", "band2"};
#define BAND 18  // 分条直送：一条 18 行，在内部 RAM 里算好就送
#define IS_DIRECT(sc) ((sc) == SC_DIRECT || (sc) == SC_BAND || (sc) == SC_DIRECT2 || (sc) == SC_BAND2)
// 分条直送（band2）：一条最高 BAND2_MAX 行
#define BAND2_MAX 24
typedef struct {
    int16_t y, h, xs, xe;  // 方块里的行、行数、送的那段 [xs, xe)
} band_t;
static band_t s_bands[160];
static int s_nbands;
static uint16_t *s_bb[2];        // 内部 RAM：两个核各一条
static uint8_t *s_grid[2];       // 内部 RAM：平滑版液体的格点草稿纸，两个核各一张
static volatile int s_half_job;  // 另一个核这一帧干什么：0 下半帧（direct2），1 奇数条（band2）
static volatile int64_t c1_comp_us, c1_tri_us, c1_blit_us;
static void make_bands(void);

static uint8_t *s_noise;                 // 内部 RAM，16 KB：每个像素取两次，放 PSRAM 太慢
static uint16_t s_lut[256], s_lut_be[256];
static uint16_t *s_screen, *s_direct;    // PSRAM：整屏（LVGL 画它）、直接送屏的方块
static uint8_t *s_tri[2];                // PSRAM：两档三角（清楚、模糊），RGB565A8
static lv_image_dsc_t s_screen_dsc, s_tri_dsc[2];
static lv_obj_t *s_screen_img, *s_tri_img[2];

static volatile int s_scene = SC_LIQUID, s_want = -1;
static volatile bool s_auto = true, s_direct_on;
static int64_t s_scene_t0, s_last_print;

// 统计：LVGL 路线在 LVGL 任务里记，直接送屏在它自己的任务里记
static bool s_need = true, s_dirty, s_rendered;
static int64_t s_render_t0;
static int s_frames, s_computes;
static int64_t s_compute_us, s_render_us;
static volatile int d_frames;
static volatile int64_t d_compute_us, d_blit_us, d_tri_us;
static uint16_t *s_band;  // 内部 RAM：一条（414 × 18）
// 双核整帧直送：下半帧交给另一个任务
static TaskHandle_t s_direct_task, s_half_task;
// 直送任务和另一个核之间用信号量打招呼，不用任务通知：送屏函数等 DMA 时用的就是调用它那个任务的通知值
// （esp_lvgl_adapter 的 xTaskNotifyWait，还会整个清零），混用会把招呼吞掉、卡死
static SemaphoreHandle_t s_half_go, s_half_done;
static liq_frame_t s_half_f;
static float s_half_soft, s_half_ang;
static volatile int64_t s_half_us;
static char s_last[220];
// 双核：另一个任务把液体和三角算进后一张，LVGL 画前一张；画完一帧就换
static uint16_t *s_buf1;
static volatile int s_front;
static volatile bool s_pipe_ready;
static TaskHandle_t s_pipe_task;
static volatile int p_computes;
static volatile int64_t p_compute_us, p_tri_us;

static uint32_t mix(uint32_t a, uint32_t b, float t) { return liq_mix(a, b, t); }

static liq_frame_t frame_at(float t, bool glow) {
    liq_frame_t f = {0};
    f.dx = 18.f * sinf(t * 2.1f), f.dy = 10.f * sinf(t * 1.7f + 1.f);
    f.f1x = 3.2f * t, f.f1y = 1.2f * t;
    f.f2x = -2.2f * t + 30.f * sinf(t * .9f), f.f2y = 1.6f * t + 30.f * cosf(t * .7f);
    f.amp = .35f + .25f * sinf(t * .5f);
    if (glow) f.glow = .15f;
    return f;
}

/** 尖朝下的三角：边到中心的距离给透明度，soft 越大边越糊。上浅下深。 */
static uint8_t *make_tri(float soft) {
    uint8_t *buf = heap_caps_malloc(TRI_W * TRI_H * 3, MALLOC_CAP_SPIRAM);
    if (!buf) return NULL;
    uint16_t *rgb = (uint16_t *)buf;
    uint8_t *alpha = buf + TRI_W * TRI_H * 2;
    const float rc = 150.f, cx = TRI_W / 2.f, cy = 115.f;
    const float vx[3] = {cx, cx - rc * .8660254f, cx + rc * .8660254f}, vy[3] = {cy + rc, cy - rc / 2, cy - rc / 2};
    const uint32_t face = mix(YK_PANEL, YK_SAGE, .22f), top = mix(face, YK_CREAM, .14f), bot = mix(face, 0, .38f);
    for (int y = 0; y < TRI_H; y++) {
        const float py = (float)y + .5f;
        const uint16_t c = liq_rgb565(mix(top, bot, (py - (cy - rc / 2)) / (1.5f * rc)), false);
        for (int x = 0; x < TRI_W; x++) {
            const float px = (float)x + .5f;
            float d = 1e9f;
            for (int e = 0; e < 3; e++) {
                const int a = e, b = (e + 1) % 3, o = (e + 2) % 3;
                float nx = vy[b] - vy[a], ny = -(vx[b] - vx[a]);
                const float len = sqrtf(nx * nx + ny * ny);
                nx /= len, ny /= len;
                if ((vx[o] - vx[a]) * nx + (vy[o] - vy[a]) * ny < 0) nx = -nx, ny = -ny;
                const float de = (px - vx[a]) * nx + (py - vy[a]) * ny;
                if (de < d) d = de;
            }
            float al = d / soft + .5f;
            al = al < 0 ? 0 : al > 1 ? 1 : al;
            rgb[y * TRI_W + x] = c;
            alpha[y * TRI_W + x] = (uint8_t)(al * 255.f + .5f);
        }
    }
    return buf;
}

static void set_dsc(lv_image_dsc_t *d, lv_color_format_t cf, int w, int h, int stride, uint32_t size, const void *data) {
    memset(d, 0, sizeof(*d));
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = cf;
    d->header.w = w, d->header.h = h, d->header.stride = stride;
    d->data_size = size;
    d->data = data;
}

static void reset_stats(void) {
    s_frames = s_computes = 0;
    s_compute_us = s_render_us = 0;
    d_frames = 0, d_compute_us = d_blit_us = d_tri_us = 0;
    c1_comp_us = c1_tri_us = c1_blit_us = 0;
    p_computes = 0, p_compute_us = p_tri_us = 0;
}

/** 换场景；在 LVGL 任务里（拿着 board_lock）。 */
static void enter(scene_t sc) {
    if (IS_DIRECT(s_scene) && sc != s_scene) {
        s_direct_on = false;
        board_direct_end();  // LVGL 接回面板，整屏重画
    }
    if (s_scene == SC_PIPE && sc != SC_PIPE) {
        s_screen_dsc.data = (const uint8_t *)s_screen;
        lv_obj_invalidate(s_screen_img);
    }
    s_scene = sc;
    s_scene_t0 = esp_timer_get_time();
    const bool tri = sc == SC_LIQUID_TRI || sc == SC_TRI_ONLY;
    for (int i = 0; i < 2; i++) lv_obj_set_hidden(s_tri_img[i], !tri);
    if (sc == SC_TRI_ONLY) {  // 液体画一次就不动了
        liq_frame_t f = frame_at(0, true);
        liq_render(s_noise, s_lut, &f, s_screen, W, CX, CX);
        lv_obj_invalidate(s_screen_img);
    }
    if (IS_DIRECT(sc)) {
        board_direct_begin();
        liq_paint_rim(s_direct, DW, 0, 0, DW, DW, CX - DX, CX - DX, CX, mix(YK_PAPER, YK_INK3, .22f), YK_PAPER,
                      mix(YK_PAPER, 0, .6f), 0, true);
        // 分条直送只送圆的弦那几块：四个角上静止的玻璃边先整块送一次
        if (sc == SC_BAND2) {  // 先整块画一帧送上去；s_direct 留着当静止的玻璃边，每条弦外面的像素从这里抄
            liq_frame_t f0 = frame_at(0, true);
            liq_render(s_noise, s_lut_be, &f0, s_direct, DW, CX - DX, CX - DX);
            make_bands();
        }
        if (sc == SC_BAND || sc == SC_BAND2) board_direct_blit(s_direct, DW, DX, DX, DW, DW);
        s_direct_on = true;
    }
    if (sc == SC_PIPE) {
        s_front = 0, s_pipe_ready = false;
        s_screen_dsc.data = (const uint8_t *)s_screen;
        xTaskNotifyGive(s_pipe_task);  // 先算进后一张
    }
    s_need = true, s_dirty = false;
    reset_stats();
    s_last_print = s_scene_t0;
    printf("MYSTIC_BALL_SPIKE_SCENE %s%s\n", NAMES[sc], s_auto ? " (auto)" : "");
}

static void print_stats(int64_t now) {
    const float secs = (float)(now - s_last_print) / 1e6f;
    float fps, compute, render, tri = 0;
    if (s_scene == SC_PIPE) {
        const int n = p_computes;
        fps = (float)s_frames / secs;
        compute = n ? (float)p_compute_us / (float)n / 1000.f : 0;
        tri = n ? (float)p_tri_us / (float)n / 1000.f : 0;
        render = s_frames ? (float)s_render_us / (float)s_frames / 1000.f : 0;
    } else if (IS_DIRECT(s_scene)) {
        const int n = d_frames;
        fps = (float)n / secs;
        compute = n ? (float)d_compute_us / (float)n / 1000.f : 0;
        tri = n ? (float)d_tri_us / (float)n / 1000.f : 0;
        render = n ? (float)d_blit_us / (float)n / 1000.f : 0;
    } else {
        fps = (float)s_frames / secs;
        compute = s_computes ? (float)s_compute_us / (float)s_computes / 1000.f : 0;
        render = s_frames ? (float)s_render_us / (float)s_frames / 1000.f : 0;
    }
    snprintf(s_last, sizeof(s_last),
             "scene=%s fps=%.1f compute_ms=%.1f tri_ms=%.1f render_ms=%.1f internal=%u internal_min=%u psram=%u",
             NAMES[s_scene], fps, compute, tri, render, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (s_scene == SC_BAND2 && d_frames) {
        const float n = (float)d_frames;
        printf("MYSTIC_BALL_SPIKE %s core1_compute_ms=%.1f core1_tri_ms=%.1f core1_blit_ms=%.1f\n", s_last,
               (float)c1_comp_us / n / 1000.f, (float)c1_tri_us / n / 1000.f, (float)c1_blit_us / n / 1000.f);
    } else {
        printf("MYSTIC_BALL_SPIKE %s\n", s_last);
    }
    reset_stats();
    s_last_print = now;
}

/** LVGL 计时器（拿着 board_lock）：上一帧画完了就算下一帧、标脏；每秒打一行。 */
static void tick(lv_timer_t *timer) {
    (void)timer;
    const int64_t now = esp_timer_get_time();
    const int want = s_want;
    if (want >= 0) {
        s_want = -1;
        enter((scene_t)want);
    } else if (s_auto && now - s_scene_t0 > SCENE_S * 1000000LL) {
        enter((scene_t)((s_scene + 1) % SC_COUNT));
    }
    if (now - s_last_print >= 1000000) print_stats(now);
    if (s_scene == SC_PIPE) {
        if (s_need && s_pipe_ready) {  // 上一帧画完了，下一帧也算好了：换过来
            s_need = false, s_pipe_ready = false;
            s_front = 1 - s_front;
            s_screen_dsc.data = (const uint8_t *)(s_front ? s_buf1 : s_screen);
            const lv_area_t a = {CX - LIQ_R, CX - LIQ_R, CX + LIQ_R - 1, CX + LIQ_R - 1};
            lv_obj_invalidate_area(s_screen_img, &a);
            s_dirty = true;
            xTaskNotifyGive(s_pipe_task);  // 接着把再下一帧算进刚换下来的那张
        }
        return;
    }
    if (IS_DIRECT(s_scene) || !s_need) return;
    s_need = false;
    const float t = (float)now / 1e6f;
    if (s_scene != SC_TRI_ONLY) {
        const int64_t c0 = esp_timer_get_time();
        liq_frame_t f = frame_at(t, s_scene == SC_LIQUID_TRI);
        liq_render(s_noise, s_lut, &f, s_screen, W, CX, CX);
        s_compute_us += esp_timer_get_time() - c0;
        s_computes++;
        const lv_area_t a = {CX - LIQ_R, CX - LIQ_R, CX + LIQ_R - 1, CX + LIQ_R - 1};
        lv_obj_invalidate_area(s_screen_img, &a);
    }
    if (s_scene != SC_LIQUID) {
        const float u = .5f + .5f * sinf(t * 3.f);
        lv_obj_set_style_image_opa(s_tri_img[0], (lv_opa_t)(255.f * u), 0);
        lv_obj_set_style_image_opa(s_tri_img[1], (lv_opa_t)(255.f * (1.f - u)), 0);
    }
    s_dirty = true;
}

static void on_render_start(lv_event_t *e) {
    (void)e;
    s_render_t0 = esp_timer_get_time();
    s_rendered = true;
}

static void on_refr_ready(lv_event_t *e) {
    (void)e;
    if (!s_dirty) return;
    if (s_rendered) {
        s_frames++;
        s_render_us += esp_timer_get_time() - s_render_t0;
    }
    s_dirty = s_rendered = false;
    s_need = true;
}

/** 分条直送的一帧：每 18 行，在内部 RAM 里先画玻璃边、再画液体、再叠距离场三角，算好就送这一条（只送圆的弦）。
 *  三角的糊边在 1.5 到 13.5 像素之间来回变，跟浮出时由糊变清一样。 */
static void band_frame(void) {
    const int64_t t0 = esp_timer_get_time();
    const float t = (float)t0 / 1e6f;
    liq_frame_t f = frame_at(t, true);
    const float u = .5f + .5f * sinf(t * 3.f), soft = 1.5f + 12.f * u, ang = .25f * sinf(t * .8f);
    const uint32_t face = mix(YK_PANEL, YK_SAGE, .22f), top = mix(face, YK_CREAM, .14f), bot = mix(face, 0, .38f);
    const uint32_t edge = mix(YK_PAPER, YK_INK3, .22f), outer = mix(YK_PAPER, 0, .6f);
    const int c = CX - DX;  // 方块里的圆心
    int64_t comp = 0, tri = 0, blit = 0;
    for (int y0 = 0; y0 < DW; y0 += BAND) {
        const int rows = y0 + BAND <= DW ? BAND : DW - y0;
        // 这几行里离圆心最近的那一行，弦最宽
        const float near = (y0 <= c && c < y0 + rows) ? 0.f : (float)(y0 > c ? y0 - c : c - (y0 + rows));
        const float hw2 = (float)((LIQ_R + 2) * (LIQ_R + 2)) - near * near;
        if (hw2 <= 0) continue;  // 整条在圆外：静止的玻璃边已经送过
        const float hw = sqrtf(hw2) + 2.f;
        int xs = (int)((float)c - hw), xe = (int)((float)c + hw) + 2;
        xs = (xs < 0 ? 0 : xs) & ~1, xe = (xe > DW ? DW : xe) & ~1;
        const int w = xe - xs;
        const int64_t a = esp_timer_get_time();
        liq_paint_rim(s_band, w, xs, y0, w, rows, c, c, CX, edge, YK_PAPER, outer, 0, true);
        liq_render_rect(s_noise, s_lut_be, &f, s_band, w, xs, y0, w, rows, c, c);
        const int64_t b = esp_timer_get_time();
        liq_tri_rect(s_band, w, xs, y0, w, rows, (float)c, (float)c, 150.f, ang, soft, top, bot, 255, true);
        const int64_t d = esp_timer_get_time();
        board_lock(-1);
        const bool ok = s_direct_on && board_direct_active() &&
                        board_direct_blit(s_band, w, DX + xs, DX + y0, w, rows) == ESP_OK;
        board_unlock();
        if (!ok) return;
        comp += b - a, tri += d - b, blit += esp_timer_get_time() - d;
    }
    d_compute_us += comp, d_tri_us += tri, d_blit_us += blit;
    d_frames++;
}

/** 一半帧：液体加三角，只写行 [ya, yb)。 */
static void half_frame(const liq_frame_t *f, float soft, float ang, int ya, int yb, uint8_t *grid) {
    const uint32_t face = mix(YK_PANEL, YK_SAGE, .22f), top = mix(face, YK_CREAM, .14f), bot = mix(face, 0, .38f);
    const int c = CX - DX;
    uint16_t *d = s_direct + ya * DW;
    liq_render_smooth(s_noise, s_lut_be, f, d, DW, 0, ya, DW, yb - ya, c, c, grid);
    liq_tri_rect(d, DW, 0, ya, DW, yb - ya, (float)c, (float)c, 150.f, ang, soft, top, bot, 255, true);
}

/** 下半帧的任务：等直送任务叫，算完回一声。 */
static void band2_compute(const band_t *b, uint16_t *buf, uint8_t *grid, int64_t *comp, int64_t *tri);
static volatile int s_half_band;

static void half_task(void *arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_half_go, portMAX_DELAY);
        const int64_t a = esp_timer_get_time();
        if (s_half_job == 1) {
            int64_t comp = 0, tri = 0;
            band2_compute(&s_bands[s_half_band], s_bb[1], s_grid[1], &comp, &tri);
            c1_comp_us += comp, c1_tri_us += tri;
        } else {
            half_frame(&s_half_f, s_half_soft, s_half_ang, CX - DX, DW, s_grid[1]);
        }
        s_half_us = esp_timer_get_time() - a;
        xSemaphoreGive(s_half_done);
    }
}

/** 切成横条：一条 24 行（约 18 条），每条按这几行里最宽的弦送。弦外面那几像素（玻璃边）每帧从静止的那张图里抄，
 *  不重算。（之前按最窄的弦切成 121 条，每送一条的固定开销太大。） */
static void make_bands(void) {
    const int c = CX - DX;
    s_nbands = 0;
    for (int y = (c - LIQ_R) & ~1; y < DW && s_nbands < (int)(sizeof(s_bands) / sizeof(s_bands[0]));) {
        const int h = y + BAND2_MAX <= DW ? BAND2_MAX : DW - y;
        const int near = (y <= c && c < y + h) ? 0 : (y > c ? y - c : c - (y + h - 1));
        const float hw2 = (float)(LIQ_R * LIQ_R - near * near);
        if (hw2 > 0) {
            const float hw = sqrtf(hw2) + 2.f;
            int xs = (int)((float)c - hw), xe = (int)((float)c + hw) + 2;
            xs = (xs < 0 ? 0 : xs) & ~1, xe = (xe > DW ? DW : xe) & ~1;
            if (xe > xs) s_bands[s_nbands++] = (band_t){(int16_t)y, (int16_t)h, (int16_t)xs, (int16_t)xe};
        }
        y += h;
    }
    printf("MYSTIC_BALL_SPIKE_BANDS %d\n", s_nbands);
}

/** 一条里液体盖不到的像素（每行左右两头）从静止的那张图（s_direct，玻璃边）里抄。液体覆盖的范围和
 *  liq_render_smooth 一样算：像素中心在半径 LIQ_R 以内的那一段。 */
static void band2_rim_spans(const band_t *b, uint16_t *buf) {
    const int c = CX - DX, w = b->xe - b->xs;
    for (int j = 0; j < b->h; j++) {
        const int y = b->y + j;
        int cov_l = 0, cov_r = 0;  // 液体在这一行盖住 [cov_l, cov_r)
        const float dy = (float)y + .5f - (float)c, hh = (float)LIQ_R * LIQ_R - dy * dy;
        if (hh > 0) {
            const float hw = sqrtf(hh);
            cov_l = (int)ceilf((float)c - hw - .5f), cov_r = (int)floorf((float)c + hw - .5f) + 1;
        }
        uint16_t *row = buf + j * w;
        const uint16_t *src = s_direct + y * DW;
        if (cov_l >= cov_r) {
            memcpy(row, src + b->xs, (size_t)w * 2);
            continue;
        }
        const int l1 = cov_l < b->xe ? cov_l : b->xe, r0 = cov_r > b->xs ? cov_r : b->xs;
        if (l1 > b->xs) memcpy(row, src + b->xs, (size_t)(l1 - b->xs) * 2);
        if (r0 < b->xe) memcpy(row + (r0 - b->xs), src + r0, (size_t)(b->xe - r0) * 2);
    }
}

/** 分条只送圆里：把一条算进内部 RAM（液体、距离场三角），不送。哪个核都能调。 */
static void band2_compute(const band_t *b, uint16_t *buf, uint8_t *grid, int64_t *comp, int64_t *tri) {
    const uint32_t face = mix(YK_PANEL, YK_SAGE, .22f), top = mix(face, YK_CREAM, .14f), bot = mix(face, 0, .38f);
    const int c = CX - DX, w = b->xe - b->xs;
    const int64_t t0 = esp_timer_get_time();
    band2_rim_spans(b, buf);
    liq_render_smooth(s_noise, s_lut_be, &s_half_f, buf, w, b->xs, b->y, w, b->h, c, c, grid);
    const int64_t t1 = esp_timer_get_time();
    liq_tri_rect(buf, w, b->xs, b->y, w, b->h, (float)c, (float)c, 150.f, s_half_ang, s_half_soft, top, bot, 255, true);
    *comp += t1 - t0, *tri += esp_timer_get_time() - t1;
}

/** 送一条。只在直送任务（核 0）里调。 */
static bool band2_send(const band_t *b, const uint16_t *buf, int64_t *blit) {
    const int w = b->xe - b->xs;
    const int64_t t0 = esp_timer_get_time();
    board_lock(-1);
    const bool ok = s_direct_on && board_direct_active() &&
                    board_direct_blit(buf, w, DX + b->xs, DX + b->y, w, b->h) == ESP_OK;
    board_unlock();
    *blit += esp_timer_get_time() - t0;
    return ok;
}

/** 分条只送圆里的一帧：两条一对，核 1 算后一条的同时核 0 算前一条并送出去，再送核 1 算好的那条。 */
static void band2_frame(void) {
    const int64_t c0 = esp_timer_get_time();
    const float t = (float)c0 / 1e6f, u = .5f + .5f * sinf(t * 3.f);
    s_half_f = frame_at(t, true);
    s_half_soft = 1.5f + 12.f * u, s_half_ang = .25f * sinf(t * .8f);
    int64_t comp = 0, tri = 0, blit = 0;
    for (int k = 0; k < s_nbands; k += 2) {
        const bool pair = k + 1 < s_nbands;
        if (pair) {
            s_half_band = k + 1, s_half_job = 1;
            xSemaphoreGive(s_half_go);
        }
        band2_compute(&s_bands[k], s_bb[0], s_grid[0], &comp, &tri);
        bool ok = band2_send(&s_bands[k], s_bb[0], &blit);
        if (pair) {
            // 等核 1 算完这一对的后一条（0.5 秒还没好就当出错，这一帧不算，不卡死）
            if (xSemaphoreTake(s_half_done, pdMS_TO_TICKS(500)) != pdTRUE) return;
            ok = ok && band2_send(&s_bands[k + 1], s_bb[1], &blit);
        }
        if (!ok) return;
    }
    d_compute_us += comp, d_tri_us += tri, d_blit_us += blit;  // 核 0 算的、核 0 送的全部；核 1 算的记在 c1_*
    d_frames++;
}

/** 双核整帧直送的一帧：上半帧自己算，下半帧另一个任务同时算，都好了整块送（玻璃边进场景时画过一次）。 */
static void direct2_frame(void) {
    const int64_t c0 = esp_timer_get_time();
    const float t = (float)c0 / 1e6f, u = .5f + .5f * sinf(t * 3.f);
    s_half_f = frame_at(t, true);
    s_half_soft = 1.5f + 12.f * u, s_half_ang = .25f * sinf(t * .8f);
    s_half_job = 0;
    xSemaphoreGive(s_half_go);
    half_frame(&s_half_f, s_half_soft, s_half_ang, 0, CX - DX, s_grid[0]);
    if (xSemaphoreTake(s_half_done, pdMS_TO_TICKS(500)) != pdTRUE) return;
    const int64_t c1 = esp_timer_get_time();
    board_lock(-1);
    const bool sent = s_direct_on && board_direct_active() && board_direct_blit(s_direct, DW, DX, DX, DW, DW) == ESP_OK;
    board_unlock();
    if (!sent) return;
    d_compute_us += c1 - c0;
    d_tri_us += s_half_us;  // 这里记的是另一个核算下半帧花的时间
    d_blit_us += esp_timer_get_time() - c1;
    d_frames++;
}

/** 直接送屏：自己的任务里算一帧、拿锁送上去，再让一让。 */
static void direct_task(void *arg) {
    (void)arg;
    for (;;) {
        if (!s_direct_on) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (s_scene == SC_BAND) {
            band_frame();
            vTaskDelay(1);
            continue;
        }
        if (s_scene == SC_BAND2) {
            band2_frame();
            vTaskDelay(1);
            continue;
        }
        if (s_scene == SC_DIRECT2) {
            direct2_frame();
            vTaskDelay(1);
            continue;
        }
        const int64_t c0 = esp_timer_get_time();
        liq_frame_t f = frame_at((float)c0 / 1e6f, false);
        liq_render_smooth(s_noise, s_lut_be, &f, s_direct, DW, 0, 0, DW, DW, CX - DX, CX - DX, s_grid[0]);
        const int64_t c1 = esp_timer_get_time();
        board_lock(-1);
        const bool sent = s_direct_on && board_direct_active() &&
                          board_direct_blit(s_direct, DW, DX, DX, DW, DW) == ESP_OK;
        board_unlock();
        if (sent) {
            d_compute_us += c1 - c0;
            d_blit_us += esp_timer_get_time() - c1;
            d_frames++;
        }
        vTaskDelay(1);
    }
}

/** 双核那一路的计算：液体加两张三角交叉淡入，写进 LVGL 现在没在画的那张。 */
static void pipe_task(void *arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_scene != SC_PIPE) continue;
        uint16_t *back = s_front ? s_screen : s_buf1;
        const int64_t c0 = esp_timer_get_time();
        const float t = (float)c0 / 1e6f;
        liq_frame_t f = frame_at(t, true);
        liq_render(s_noise, s_lut, &f, back, W, CX, CX);
        const int64_t c1 = esp_timer_get_time();
        const float u = .5f + .5f * sinf(t * 3.f);
        liq_blend_rgb565a8(back, W, CX - TRI_W / 2, CX - 115, s_tri[0], TRI_W, TRI_H, (int)(255.f * u), false);
        liq_blend_rgb565a8(back, W, CX - TRI_W / 2, CX - 115, s_tri[1], TRI_W, TRI_H, (int)(255.f * (1.f - u)), false);
        p_compute_us += c1 - c0;
        p_tri_us += esp_timer_get_time() - c1;
        p_computes++;
        s_pipe_ready = true;
    }
}

void spike_start(lv_obj_t *screen) {
    s_noise = heap_caps_malloc(LIQ_NOISE * LIQ_NOISE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_screen = heap_caps_malloc(W * W * 2, MALLOC_CAP_SPIRAM);
    s_direct = heap_caps_malloc(DW * DW * 2, MALLOC_CAP_SPIRAM);
    s_buf1 = heap_caps_malloc(W * W * 2, MALLOC_CAP_SPIRAM);
    s_band = heap_caps_malloc(DW * BAND * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    for (int i = 0; i < 2; i++) {
        s_bb[i] = heap_caps_malloc(DW * BAND2_MAX * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        s_grid[i] = heap_caps_malloc(LIQ_GRID_BYTES(DW, DW), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    s_tri[0] = make_tri(1.5f);
    s_tri[1] = make_tri(14.f);
    if (!s_noise || !s_screen || !s_direct || !s_buf1 || !s_band || !s_bb[0] || !s_bb[1] || !s_grid[0] || !s_grid[1] || !s_tri[0] || !s_tri[1]) {
        printf("MYSTIC_BALL_SPIKE 内存不够，摸底没开始\n");
        return;
    }
    liq_make_noise(s_noise, 7);
    const uint32_t stops[4] = {0x000000, mix(0x000000, YK_SAGE, .10f), mix(YK_PAPER, YK_SAGE, .18f),
                               mix(YK_PANEL, YK_SAGE, .45f)};
    const float at[4] = {0, .35f, .7f, 1};
    liq_make_lut(s_lut, stops, at, 4, false);
    liq_make_lut(s_lut_be, stops, at, 4, true);
    liq_paint_rim(s_screen, W, 0, 0, W, W, CX, CX, CX, mix(YK_PAPER, YK_INK3, .22f), YK_PAPER, mix(YK_PAPER, 0, .6f), 0,
                  false);
    liq_paint_rim(s_buf1, W, 0, 0, W, W, CX, CX, CX, mix(YK_PAPER, YK_INK3, .22f), YK_PAPER, mix(YK_PAPER, 0, .6f), 0,
                  false);
    liq_frame_t f = frame_at(0, false);
    liq_render(s_noise, s_lut, &f, s_screen, W, CX, CX);

    set_dsc(&s_screen_dsc, LV_COLOR_FORMAT_RGB565, W, W, W * 2, W * W * 2, s_screen);
    s_screen_img = lv_image_create(screen);
    lv_image_set_src(s_screen_img, &s_screen_dsc);
    lv_obj_set_pos(s_screen_img, 0, 0);
    for (int i = 0; i < 2; i++) {
        set_dsc(&s_tri_dsc[i], LV_COLOR_FORMAT_RGB565A8, TRI_W, TRI_H, TRI_W * 2, TRI_W * TRI_H * 3, s_tri[i]);
        s_tri_img[i] = lv_image_create(screen);
        lv_image_set_src(s_tri_img[i], &s_tri_dsc[i]);
        lv_obj_set_pos(s_tri_img[i], CX - TRI_W / 2, CX - 115);
        lv_obj_set_hidden(s_tri_img[i], true);
    }
    lv_display_t *disp = lv_display_get_default();
    lv_display_add_event_cb(disp, on_render_start, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(disp, on_refr_ready, LV_EVENT_REFR_READY, NULL);
    // 两个算的任务钉在两个核上：不钉的话会被排到同一个核上轮流跑，双核等于没用
    s_half_go = xSemaphoreCreateBinary();
    s_half_done = xSemaphoreCreateBinary();
    xTaskCreatePinnedToCore(direct_task, "spike_direct", 4096, NULL, 3, &s_direct_task, 0);
    xTaskCreatePinnedToCore(half_task, "spike_half", 4096, NULL, 3, &s_half_task, 1);
    xTaskCreate(pipe_task, "spike_pipe", 4096, NULL, 3, &s_pipe_task);
    s_scene_t0 = s_last_print = esp_timer_get_time();
    lv_timer_create(tick, 2, NULL);
    printf("MYSTIC_BALL_SPIKE_SCENE %s (auto)\n", NAMES[SC_LIQUID]);
}

void spike_next(void) {
    s_auto = false;
    s_want = (s_scene + 1) % SC_COUNT;
}

static int spike_cmd(int argc, char **argv) {
    if (argc < 2) {
        printf("spike <liquid|liquid+tri|tri-only|direct|pipeline|band|direct2|band2|auto>；现在：%s\n", s_last);
        return 0;
    }
    if (!strcmp(argv[1], "auto")) {
        s_auto = true;
        s_want = SC_LIQUID;
        return 0;
    }
    for (int i = 0; i < SC_COUNT; i++)
        if (!strcmp(argv[1], NAMES[i])) {
            s_auto = false;
            s_want = i;
            return 0;
        }
    printf("不认识的场景：%s\n", argv[1]);
    return 1;
}

void spike_register_console(void) {
    const esp_console_cmd_t cmd = {.command = "spike", .help = "摸底场景：liquid|liquid+tri|tri-only|direct|pipeline|band|direct2|band2|auto",
                                   .func = spike_cmd};
    esp_console_cmd_register(&cmd);
}

void spike_status(cJSON *reply) {
    cJSON_AddStringToObject(reply, "scene", NAMES[s_scene]);
    cJSON_AddBoolToObject(reply, "auto", s_auto);
    cJSON_AddStringToObject(reply, "last", s_last);
}
