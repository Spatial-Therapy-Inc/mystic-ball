// 真机摸底（design/plan.md 6.1 第 2 步）：轮流跑四个场景，每秒打一行帧数、耗时和内存，定下液体用 LVGL 画还是直接送屏。
//   liquid      整个液体窗口每帧重算，经 LVGL 画（空着、摇着时的情形）
//   liquid+tri  再叠两张三角交叉淡入（浮出、显字时的情形）
//   tri-only    液体不动，只有三角在变（液体冻住时浮出要多少）
//   direct      液体每帧重算，绕过 LVGL 直接送屏（board_direct）
//   pipeline    另一个任务把液体和三角算进后一张（双缓冲），LVGL 只画前一张：两个核同时干
//   band        分条直送：每 18 行在内部 RAM 里算好液体和距离场三角就送，整帧不落 PSRAM
//   direct2     整帧直送，上下两半分给两个核同时算（液体加距离场三角），玻璃边只画一次
//   band2       分条只送圆里：每条只送圆里那段（不碰玻璃边），两个核各算各的条、各自送，算和送错开
// 日志一行：MYSTIC_BALL_SPIKE scene=… fps=… compute_ms=… render_ms=… internal=… internal_min=… psram=…
#pragma once

#include "cJSON.h"
#include "lvgl.h"

/** 在 screen 上搭好画面，开始自动轮换（每个场景 8 秒）。拿着 board_lock 调。 */
void spike_start(lv_obj_t *screen);
/** 下一个场景，停止自动轮换（侧键短按）。哪个任务都能调。 */
void spike_next(void);
/** 控制台命令 spike <liquid|liquid+tri|tri-only|direct|pipeline|band|direct2|band2|auto>。 */
void spike_register_console(void);
/** yk cmd mysticball.status 的回答：现在的场景和上一秒的数。 */
void spike_status(cJSON *reply);
