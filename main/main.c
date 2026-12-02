// 答案球（Mystic Ball）：心里想个问题，摇一摇，答案自然浮现。玩法和画面见 design/plan.md。
// 启动顺序照模板：NVS（不擦）→ yaykit_app（开机崩溃保护）→ 屏幕 → 时钟 → 振动 → 侧键 → Yaykit Link → 启动参数 →
// 姿态 → 声音 → 画面（ui.c）→ 控制台 → yk_app_ready()。
// 侧键：短按在答案在屏上时让它沉下去、空着时息屏（ui_key → ball.c）；按住不用，交给系统问「回到主屏幕说？」；
// 双击是系统的应用环。
#include <stdio.h>
#include <string.h>

#include "ball.h"
#include "board.h"
#include "cJSON.h"
#include "cjk_font.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sound.h"
#include "ui.h"
#include "yaykit_app.h"
#include "yaykit_haptic.h"
#include "yaykit_key.h"
#include "yaykit_link.h"
#include "yaykit_motion.h"
#include "yaykit_ui.h"

#define APP_SLUG "mystic-ball"
#define NVS_NS   "yk_mysticball"  // 只写自己的命名空间（简称 mysticball）
static const char *TAG = "mystic-ball";

static int s_last_saved = -1;

static int load_last(void) {
    nvs_handle_t h;
    int8_t v = -1;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i8(h, "last", &v);
        nvs_close(h);
    }
    return s_last_saved = v;
}

/** 只在离开时写一次，而且变了才写（审核 F-06：写 Flash 不能太勤）。 */
static void save_last(int last) {
    if (last < 0 || last == s_last_saved) return;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_i8(h, "last", (int8_t)last) == ESP_OK && nvs_commit(h) == ESP_OK) s_last_saved = last;
    nvs_close(h);
}

static bool on_key(const yk_key_event_t *ev, void *ctx) {
    (void)ctx;
    if (ev->type != YK_KEY_TAP) return false;  // 按住交给系统；双击是 yaykit_app 的
    ui_key();
    return true;
}

/** 离开前（双击开应用环、app.exit），最多 400 毫秒：停画、静音，记下上一句，留一句给伙伴念。 */
static void on_leave(void *ctx) {
    (void)ctx;
    int asks = 0, last = -1;
    ui_leave(&asks, &last);
    save_last(last);
    if (asks <= 0) return;  // 一次没问：主固件直接回来，不念
    char sentence[200];
    ui_result(sentence, sizeof(sentence));
    yk_summary_t summary;
    yk_summary_init(&summary);
    char value[12];
    snprintf(value, sizeof(value), "%d", asks);
    yk_summary_stat(&summary, value, yk_app_english() ? "asks" : "次");
    yk_app_set_result_summary(sentence, &summary, NULL);
}

static esp_err_t on_command(const char *name, const cJSON *args, cJSON *reply, const char **code, void *ctx) {
    (void)ctx;
    yk_app_input();
    esp_err_t err = yk_app_command(name, args, reply, code);  // app.exit、app.recovery、app.status
    if (err != ESP_ERR_NOT_SUPPORTED) return err;
    if (!strcmp(name, "mysticball.status")) {
        ui_status(reply);
        return ESP_OK;
    }
    if (!strcmp(name, "mysticball.show")) {  // {"i": 0..19, "en": false}：直接画出第 i 句，逐句截图核排版
        const cJSON *i = cJSON_GetObjectItem(args, "i"), *en = cJSON_GetObjectItem(args, "en");
        if (!cJSON_IsNumber(i) || i->valueint < 0 || i->valueint > 19) {
            *code = "BAD_ARGS";
            return ESP_ERR_INVALID_ARG;
        }
        ui_show(i->valueint, cJSON_IsTrue(en));
        return ESP_OK;
    }
    if (!strcmp(name, "mysticball.ask")) {  // 不摇也问一次（像点一下屏幕）
        ui_ask();
        return ESP_OK;
    }
    *code = "UNKNOWN_COMMAND";
    return ESP_ERR_NOT_SUPPORTED;
}

static int heap_cmd(int argc, char **argv) {
    (void)argc, (void)argv;
    printf("HEAP internal=%u internal_min=%u psram=%u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return 0;
}

static void start_console(void) {
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    cfg.prompt = APP_SLUG ">";
    cfg.task_stack_size = 8192;
    esp_console_dev_usb_serial_jtag_config_t usb = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&usb, &cfg, &repl));
    esp_console_register_help_command();
    ESP_ERROR_CHECK(yk_link_register_console());
    ESP_ERROR_CHECK(yk_app_register_console());
    yk_ui_register_snapshot();
    const esp_console_cmd_t heap = {.command = "heap", .help = "available memory", .func = heap_cmd};
    ESP_ERROR_CHECK(esp_console_cmd_register(&heap));
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

/** 启动参数 {"question": "今晚吃火锅吗", "reveal": "wait"}：问题原话（显示在上方、放进结果那句）；
 *  伙伴用说话打开的（intent 是 voice），默认一打开就出答案，传了 "wait" 才等用户摇；
 *  从应用环点开、装完打开的（intent 是 home、install）等用户摇（ball_reveal_on_launch）。 */
static void read_launch(char *question, size_t size, bool *reveal_now) {
    question[0] = 0, *reveal_now = false;
    yk_launch_t launch;
    if (yk_app_launch(&launch) != ESP_OK || !launch.present) return;
    printf("MYSTIC_BALL_LAUNCH intent=%s\n", launch.intent);  // 问题原话不打进日志（审核 F-03）
    cJSON *p = cJSON_Parse(launch.params);
    const cJSON *q = p ? cJSON_GetObjectItem(p, "question") : NULL, *r = p ? cJSON_GetObjectItem(p, "reveal") : NULL;
    if (cJSON_IsString(q) && q->valuestring) snprintf(question, size, "%s", q->valuestring);
    *reveal_now = ball_reveal_on_launch(true, launch.intent, cJSON_IsString(r) ? r->valuestring : NULL);
    cJSON_Delete(p);
}

void app_main(void) {
    // 1. NVS：绝不擦（所有应用共用，Wi-Fi 也存在里面）
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) ESP_LOGE(TAG, "NVS unavailable (%s); running without saved settings", esp_err_to_name(err));
    // 2. yaykit_app 第一个：下面哪里崩了都算进开机崩溃保护
    ESP_ERROR_CHECK(yk_app_start(&(yk_app_config_t){.slug = APP_SLUG, .version = APP_VERSION}));
    yk_app_on_leave(on_leave, NULL);
    // 3. 屏幕先黑着，画好第一帧再亮；时钟和时区（夜里声音减半要知道几点）；振动
    if (!board_display_start_opts(&(board_display_opts_t){.start_dark = true})) {
        ESP_LOGE(TAG, "display failed");
        return;
    }
    board_rtc_init();
    board_pref_tz_apply(NULL);
    if (yk_haptic_init() != ESP_OK) ESP_LOGW(TAG, "振动没起来，照常跑");
    // 4. 侧键（delay_tap：双击的第一下不算短按）
    ESP_ERROR_CHECK(yk_key_init(&(yk_key_config_t){.delay_tap = true}));
    ESP_ERROR_CHECK(yk_app_on_key(on_key, NULL));
    // 5. Yaykit Link：USB 上的 yk info、yk cmd
    const yk_link_config_t link = {.board = "tikpal-r1", .app_slug = APP_SLUG, .app_version = APP_VERSION,
                                   .layout = "yaykit-v1", .idle_seconds = 90, .on_command = on_command};
    ESP_ERROR_CHECK(yk_link_init(&link));
    // 6. 启动参数
    static char question[160];
    bool reveal_now;
    read_launch(question, sizeof(question), &reveal_now);
    // 7. 姿态：要摇、要每帧拿线加速度推液体，用 224 Hz；没找到传感器就照常跑（只能点）。
    //    摇的门槛从默认的 0.8 g 降到 0.5 g：真机上轻轻摇两下液体就在晃、声音也在变，却不算「摇」（2026-11-30 试的）。
    //    还是要 1 秒里 3 个来回的峰，拿起、放下不算。
    static yk_motion_thresholds_t th;
    yk_motion_default_thresholds(&th);
    th.shake_peak_g = .5f;
    th.shake_end_ms = 300;  // 停手 0.3 秒就算摇完（默认 0.4），答案早一点开始浮
    err = yk_motion_start(&(yk_motion_config_t){.odr_hz = 224, .thresholds = &th});
    if (err != ESP_OK) ESP_LOGW(TAG, "姿态没起来（%s），只能点屏幕问", esp_err_to_name(err));
    // 8. 声音
    sound_start();
    // 9. 画面
    board_lock(-1);
    ESP_ERROR_CHECK(cjk_font_init());
    board_unlock();
    ui_start(question, reveal_now, load_last());
    // 10. 控制台起来以后 yk_app_ready()
    start_console();
    yk_app_ready();
}
