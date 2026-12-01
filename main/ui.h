// 答案球的画面和主循环（design/plan.md 6.2「定下来的画法」）。
// 一个「球」任务每帧：收姿态事件和点按，推着玩法（ball）、浮出（rise）、液体惯性（slosh）、颗粒气泡（motes）走，
// 再画一帧（上下两半，两个核同时画）、送上屏：动得厉害的那几秒直接送屏，空着和出了答案时经 LVGL。
// 系统界面（应用环、「回到主屏幕说？」、应用码、顶边下拉）一出来就交回 LVGL；送屏的任务半秒没动静，LVGL 自己收回。
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"

/** 建画面、开任务。在 app_main 里、cjk_font_init() 之后、不拿 board_lock 时调。question、reveal_now 是启动参数。 */
void ui_start(const char *question, bool reveal_now, int last_answer);
/** 侧键短按（哪个任务都能调）。 */
void ui_key(void);
/** 离开前（yk_app_on_leave，最多 400 毫秒）：停画、交回 LVGL、静音。回问了几次、最后一句是第几句。 */
void ui_leave(int *asks, int *last);
/** 给伙伴念的那句（离开时）。 */
size_t ui_result(char *buf, size_t size);
/** 开发命令：直接把第 i 句画出来（逐句截图）；不摇也问一次；现在的状态。 */
void ui_show(int i, bool english);
void ui_ask(void);
void ui_status(cJSON *reply);
