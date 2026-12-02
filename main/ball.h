// 答案球的玩法：20 句答案、不连着重复的抽法、状态机、提示、给伙伴念的那句结果。纯 C，不依赖 ESP-IDF，
// 主机测试见 test/test_ball.c。规则在 design/plan.md 第 2 节。
//
// 用法：界面把发生的事（摇开始、摇结束、点、侧键、扣下、翻回、拿起、答案定住了、答案散完了）交给 ball_event()，
// 每帧调 ball_tick()；两个都回一个 ball_out_t，照里面的 act 去做（开始浮、沉下去、熄屏……）。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BALL_ANSWERS 20

typedef enum { BALL_YES, BALL_MAYBE, BALL_NO } ball_tone_t;

typedef struct {
    ball_tone_t tone;
    const char *zh, *en;
} ball_answer_t;

extern const ball_answer_t ball_answers[BALL_ANSWERS];

typedef enum {
    BALL_IDLE,      // 空着，等人想问题
    BALL_STIR,      // 摇着
    BALL_QUIET,     // 停手了，静一会儿（悬念）；答案已经选好
    BALL_RISE,      // 墨在聚、字在凝
    BALL_SHOWN,     // 答案在屏上
    BALL_SINKING,   // 答案在散，散完回到空着
    BALL_DARK,      // 扣着
    BALL_OFF,       // 息屏
    BALL_QUESTION,  // 带着问题打开，问题在上方显示着
} ball_state_t;

typedef enum {
    BALL_EV_SHAKE_START,
    BALL_EV_SHAKE_END,
    BALL_EV_TAP,        // 点屏幕
    BALL_EV_KEY,        // 侧键短按
    BALL_EV_FACE_DOWN,  // 扣下
    BALL_EV_FACE_UP,    // 翻回来
    BALL_EV_LIFT,       // 拿起
    BALL_EV_RISEN,      // 界面：字定住了
    BALL_EV_SUNK,       // 界面：答案散完了（被新的一次浮出顶掉的那次不报）
} ball_event_t;

// 界面要做的事，可以几样一起
enum {
    BALL_DO_PREPARE = 1 << 0,     // 选好了答案（ball_t.answer）：趁静的时候按最后的朝向把字画好
    BALL_DO_RISE = 1 << 1,        // 开始浮
    BALL_DO_SINK = 1 << 2,        // 答案散开，时长 sink_s
    BALL_DO_CLEAR = 1 << 3,       // 答案马上不见（扣下）
    BALL_DO_SCREEN_OFF = 1 << 4,
    BALL_DO_SCREEN_ON = 1 << 5,
    BALL_DO_SILENCE = 1 << 6,     // 停所有声音
    BALL_DO_CHURN = 1 << 7,       // 液体自己翻搅一下（带着问题打开、直接出答案）
};

typedef struct {
    unsigned act;  // BALL_DO_* 的组合
    float sink_s;  // BALL_DO_SINK 时沉多久（秒）
} ball_out_t;

typedef struct {
    float quiet_min, quiet_max;          // 摇完以后静多久（每次随机），秒
    float tap_quiet_min, tap_quiet_max;  // 点一下以后静多久
    float flip_quiet;                    // 翻回来以后静多久
    float question_s;                    // 带着问题打开，问题显示多久
    float question_quiet;                // 问题沉下去以后，翻搅加静一共多久
    float shown_timeout;                 // 答案在屏上多久没人动就沉下去
    float hint_delay;                    // 空着多久以后浮出提示
    float sink_fast, sink_tap, sink_key, sink_slow;  // 被摇散、被点、按侧键、没人动时沉下去的时长
} ball_config_t;

typedef struct {
    ball_config_t cfg;
    ball_state_t state;
    float t;          // 在这个状态里过了多久（秒）
    float quiet;      // 这一次要静多久
    int answer;       // 这一次的答案（-1：还没有）
    int last;         // 上一次的答案（-1：没有），抽的时候避开它
    int asks;         // 这次打开问了几次
    bool showing;     // 屏上有答案（在聚、在屏上、在散）
    bool reveal_now;  // 带着问题打开时直接出答案
    bool hint_short;  // 提示只写「摇一摇」（问题已经有了）
    uint32_t rng;     // 随机数的状态（主机测试里固定种子）
} ball_t;

void ball_config_default(ball_config_t *c);
/** seed：随机种子（真机上用硬件随机数）；last：上次存下的答案，-1 没有。 */
void ball_init(ball_t *b, const ball_config_t *c, uint32_t seed, int last);
/** 打开时调一次。question：伙伴带了问题；reveal_now：一打开就出答案。 */
ball_out_t ball_launch(ball_t *b, bool question, bool reveal_now);
/** 一打开要不要马上出答案。launched：有启动记录；intent：启动记录里的 intent（"voice" 说话打开、"home" 从应用环点开、
 *  "install" 装完打开……）；reveal：启动参数 reveal（"now"、"wait"，没传是 NULL）。
 *  参数明确说了算（"now" 出、"wait" 等）；没说就看 intent：只有说话打开默认出答案，别的（点应用环、装完打开）等用户摇。 */
bool ball_reveal_on_launch(bool launched, const char *intent, const char *reveal);
ball_out_t ball_event(ball_t *b, ball_event_t ev);
ball_out_t ball_tick(ball_t *b, float dt);

/** 抽一句：均匀地从和上一次不一样的 19 句里抽（第一次从 20 句里抽），记成「上一次」。 */
int ball_pick(ball_t *b);
/** 这时候要不要一直亮屏（摇着到浮出、问题显示着），审核 F-07。 */
bool ball_keep_screen_on(const ball_t *b);
/** 提示：0 不出，1「想个问题 / 摇一摇」，2「摇一摇」。 */
int ball_hint(const ball_t *b);
/** 第 i 句的字；english 为假时是中文。 */
const char *ball_text(int i, bool english);
/** 给伙伴念的那句（一次没问就是空串，回 0）。question 是带进来的问题原话，没有就 NULL。 */
size_t ball_result(const ball_t *b, bool english, const char *question, char *buf, size_t size);
