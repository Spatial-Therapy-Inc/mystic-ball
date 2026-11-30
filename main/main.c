// 答案球（Mystic Ball）。现在是真机摸底版（design/plan.md 6.1 第 2 步）：屏上轮流跑液体的几个画法，每秒打一行帧数。
// 启动顺序照模板：NVS（不擦）→ yaykit_app（开机崩溃保护）→ 屏幕 → 侧键 → Yaykit Link → 画面 → 控制台 → yk_app_ready()。
// 侧键短按：换下一个场景（停止自动轮换）；按住不用，交给系统；双击是系统的应用环。
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "cjk_font.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "spike.h"
#include "yaykit_app.h"
#include "yaykit_key.h"
#include "yaykit_link.h"
#include "yaykit_ui.h"

#define APP_SLUG "mystic-ball"
static const char *TAG = "mystic-ball";

static bool on_key(const yk_key_event_t *ev, void *ctx) {
    (void)ctx;
    if (ev->type != YK_KEY_TAP) return false;  // 按住交给系统；双击是 yaykit_app 的
    spike_next();
    return true;
}

static esp_err_t on_command(const char *name, const cJSON *args, cJSON *reply, const char **code, void *ctx) {
    (void)ctx;
    yk_app_input();
    esp_err_t err = yk_app_command(name, args, reply, code);  // app.exit、app.recovery、app.status
    if (err != ESP_ERR_NOT_SUPPORTED) return err;
    if (!strcmp(name, "mysticball.status")) {
        spike_status(reply);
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
    spike_register_console();
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

void app_main(void) {
    // 1. NVS：绝不擦（所有应用共用，Wi-Fi 也存在里面）
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) ESP_LOGE(TAG, "NVS unavailable (%s); running without saved settings", esp_err_to_name(err));
    // 2. yaykit_app 第一个：下面哪里崩了都算进开机崩溃保护
    ESP_ERROR_CHECK(yk_app_start(&(yk_app_config_t){.slug = APP_SLUG, .version = APP_VERSION}));
    // 3. 屏幕先黑着，画好第一帧再亮；再接侧键（delay_tap：双击的第一下不算短按）
    if (!board_display_start_opts(&(board_display_opts_t){.start_dark = true})) {
        ESP_LOGE(TAG, "display failed");
        return;
    }
    ESP_ERROR_CHECK(yk_key_init(&(yk_key_config_t){.delay_tap = true}));
    ESP_ERROR_CHECK(yk_app_on_key(on_key, NULL));
    // 4. Yaykit Link：USB 上的 yk info、yk cmd
    const yk_link_config_t link = {.board = "tikpal-r1", .app_slug = APP_SLUG, .app_version = APP_VERSION,
                                   .layout = "yaykit-v1", .idle_seconds = 90, .on_command = on_command};
    ESP_ERROR_CHECK(yk_link_init(&link));
    // 5. 启动参数：摸底版不用，只打一行
    yk_launch_t launch;
    if (yk_app_launch(&launch) == ESP_OK && launch.present)
        printf("MYSTIC_BALL_LAUNCH intent=%s params=%s\n", launch.intent, launch.params);

    // 6. 画面
    board_lock(-1);
    ESP_ERROR_CHECK(cjk_font_init());
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_style_bg_color(screen, lv_color_hex(YK_PAPER), 0);
    lv_obj_set_style_pad_all(screen, 0, 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    spike_start(screen);
    lv_screen_load(screen);
    lv_refr_now(NULL);
    board_brightness_set(yk_app_brightness());
    board_unlock();
    // 摸底时屏幕一直亮着（只在这个摸底版里这样；正式版只在摇和浮出时开，审核 F-07）
    yk_app_keep_screen_on(true);
    // 7. 控制台起来以后 yk_app_ready()
    start_console();
    yk_app_ready();
}
