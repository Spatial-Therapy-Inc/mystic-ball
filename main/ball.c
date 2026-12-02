#include "ball.h"

#include <stdio.h>
#include <string.h>

// 自己写的 20 句：是 10、说不准 5、否 5（design/plan.md 2.4）。不用原版玩具那 20 句。
const ball_answer_t ball_answers[BALL_ANSWERS] = {
    {BALL_YES, "去吧", "Go on"},
    {BALL_YES, "当然", "Of course"},
    {BALL_YES, "放心去做", "Go ahead, fearlessly"},
    {BALL_YES, "星星点头了", "The stars nod"},
    {BALL_YES, "时机正好", "The timing is right"},
    {BALL_YES, "十有八九", "Nine times in ten"},
    {BALL_YES, "心想事成", "It will come true"},
    {BALL_YES, "值得一试", "Worth a try"},
    {BALL_YES, "风在你这边", "The wind is with you"},
    {BALL_YES, "就是现在", "Now is the time"},
    {BALL_MAYBE, "雾还没散", "The mist hasn\xE2\x80\x99t cleared"},
    {BALL_MAYBE, "再问一次", "Ask once more"},
    {BALL_MAYBE, "明天再看", "Look again tomorrow"},
    {BALL_MAYBE, "你心里有数", "You already know"},
    {BALL_MAYBE, "先静一静", "Be still a moment"},
    {BALL_NO, "再等等", "Wait a little"},
    {BALL_NO, "别急着答应", "Don\xE2\x80\x99t say yes yet"},
    {BALL_NO, "换条路走", "Try another path"},
    {BALL_NO, "星星摇头了", "The stars shake their heads"},
    {BALL_NO, "先放一放", "Let it rest"},
};

void ball_config_default(ball_config_t *c) {
    *c = (ball_config_t){
        // 2026-11-30 真机上试：原型的时长（停手到读出答案约 5 秒）拿在手里等着嫌慢，缩到 3.5 秒左右；
        // 2026-12-01 再试墨聚成字还嫌字出来慢，静的这段再缩短，停手到读出答案 2 秒左右
        .quiet_min = .3f, .quiet_max = .6f,
        .tap_quiet_min = .3f, .tap_quiet_max = .5f,
        .flip_quiet = .3f,
        .question_s = 2.6f, .question_quiet = 1.3f,
        .shown_timeout = 20.f,
        .hint_delay = .8f,
        .sink_fast = .35f, .sink_tap = .5f, .sink_key = .9f, .sink_slow = 2.2f,
    };
}

void ball_init(ball_t *b, const ball_config_t *c, uint32_t seed, int last) {
    *b = (ball_t){.cfg = *c, .state = BALL_IDLE, .answer = -1, .last = last, .rng = seed ? seed : 0x9E3779B9u};
    if (b->last < 0 || b->last >= BALL_ANSWERS) b->last = -1;
}

// xorshift32：够用，种子一样结果就一样
static uint32_t next(ball_t *b) {
    uint32_t x = b->rng;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return b->rng = x;
}

static float rand01(ball_t *b) { return (float)(next(b) >> 8) / 16777216.f; }

int ball_pick(ball_t *b) {
    int i;
    if (b->last < 0) {
        i = (int)(next(b) % BALL_ANSWERS);
    } else {
        i = (int)(next(b) % (BALL_ANSWERS - 1));  // 19 句里抽，跳过上一次那句
        if (i >= b->last) i++;
    }
    return b->last = i;
}

static void set(ball_t *b, ball_state_t s) {
    b->state = s;
    b->t = 0;
}

/** 问一次：选好答案，静 quiet 秒再浮。 */
static ball_out_t ask(ball_t *b, float quiet) {
    set(b, BALL_QUIET);
    b->quiet = quiet;
    b->answer = ball_pick(b);
    b->asks++;
    b->hint_short = false;
    return (ball_out_t){BALL_DO_PREPARE, 0};
}

static float between(ball_t *b, float lo, float hi) { return hi > lo ? lo + (hi - lo) * rand01(b) : lo; }

bool ball_reveal_on_launch(bool launched, const char *intent, const char *reveal) {
    if (!launched) return false;
    if (reveal && !strcmp(reveal, "wait")) return false;
    if (reveal && !strcmp(reveal, "now")) return true;
    return intent && !strcmp(intent, "voice");
}

ball_out_t ball_launch(ball_t *b, bool question, bool reveal_now) {
    b->reveal_now = reveal_now;
    if (question) {
        set(b, BALL_QUESTION);
        return (ball_out_t){0, 0};
    }
    if (reveal_now) {
        ball_out_t o = ask(b, b->cfg.question_quiet);
        o.act |= BALL_DO_CHURN;
        return o;
    }
    set(b, BALL_IDLE);
    return (ball_out_t){0, 0};
}

ball_out_t ball_event(ball_t *b, ball_event_t ev) {
    ball_out_t o = {0, 0};
    const ball_state_t s = b->state;
    switch (ev) {
    case BALL_EV_SHAKE_START:
        // 扣着、问题还在显示时不算；息屏时摇一下就亮屏，直接开始问
        if (s == BALL_DARK || s == BALL_QUESTION) break;
        if (s == BALL_OFF) o.act |= BALL_DO_SCREEN_ON;
        if (b->showing) o.act |= BALL_DO_SINK, o.sink_s = b->cfg.sink_fast;  // 答案被搅散
        set(b, BALL_STIR);
        break;
    case BALL_EV_SHAKE_END:
        if (s == BALL_STIR) o = ask(b, between(b, b->cfg.quiet_min, b->cfg.quiet_max));
        break;
    case BALL_EV_TAP:
        if (s == BALL_OFF) {  // 息屏时第一下只亮屏
            set(b, BALL_IDLE);
            o.act = BALL_DO_SCREEN_ON;
        } else if (s == BALL_IDLE || s == BALL_SHOWN || s == BALL_SINKING) {
            unsigned extra = 0;
            float sink = 0;
            if (b->showing) extra = BALL_DO_SINK, sink = b->cfg.sink_tap;
            o = ask(b, between(b, b->cfg.tap_quiet_min, b->cfg.tap_quiet_max));
            o.act |= extra, o.sink_s = sink;
        }
        // 摇着、静着、在浮时点一下：界面让液体晃一下就好，状态不变
        break;
    case BALL_EV_KEY:
        if (s == BALL_OFF) {
            set(b, BALL_IDLE);
            o.act = BALL_DO_SCREEN_ON;
        } else if (s == BALL_DARK) {
            // 扣着时不管
        } else if (s == BALL_IDLE || (s == BALL_SINKING && !b->showing)) {
            set(b, BALL_OFF);  // 主界面短按：息屏，跟主固件一样
            o.act = BALL_DO_SCREEN_OFF | BALL_DO_SILENCE;
        } else if (b->showing) {
            if (s != BALL_SINKING) o.act = BALL_DO_SINK, o.sink_s = b->cfg.sink_key;
            o.act |= BALL_DO_SILENCE;
            set(b, BALL_SINKING);
        } else {
            set(b, BALL_IDLE);  // 摇着、静着、问题显示着：停下，回到空着
            o.act = BALL_DO_SILENCE;
        }
        break;
    case BALL_EV_FACE_DOWN:
        if (s != BALL_DARK) {
            set(b, BALL_DARK);
            b->showing = false;
            o.act = BALL_DO_CLEAR | BALL_DO_SCREEN_OFF | BALL_DO_SILENCE;
        }
        break;
    case BALL_EV_FACE_UP:
        if (s == BALL_DARK) {  // 翻回来就是问一次
            o = ask(b, b->cfg.flip_quiet);
            o.act |= BALL_DO_SCREEN_ON;
        }
        break;
    case BALL_EV_LIFT:
        if (s == BALL_OFF) {
            set(b, BALL_IDLE);
            o.act = BALL_DO_SCREEN_ON;
        }
        break;
    case BALL_EV_RISEN:
        if (s == BALL_RISE) set(b, BALL_SHOWN);
        break;
    case BALL_EV_SUNK:
        b->showing = false;
        if (s == BALL_SINKING) set(b, BALL_IDLE);
        break;
    }
    return o;
}

ball_out_t ball_tick(ball_t *b, float dt) {
    ball_out_t o = {0, 0};
    if (dt > 0) b->t += dt;
    switch (b->state) {
    case BALL_QUIET:
        if (b->t >= b->quiet) {
            set(b, BALL_RISE);
            b->showing = true;
            o.act = BALL_DO_RISE;
        }
        break;
    case BALL_SHOWN:
        if (b->t >= b->cfg.shown_timeout) {
            set(b, BALL_SINKING);
            o.act = BALL_DO_SINK, o.sink_s = b->cfg.sink_slow;
        }
        break;
    case BALL_QUESTION:
        if (b->t >= b->cfg.question_s) {
            if (b->reveal_now) {
                o = ask(b, b->cfg.question_quiet);
                o.act |= BALL_DO_CHURN;
            } else {
                set(b, BALL_IDLE);
                b->hint_short = true;
            }
        }
        break;
    case BALL_SINKING:
        if (!b->showing) set(b, BALL_IDLE);
        break;
    default:
        break;
    }
    return o;
}

bool ball_keep_screen_on(const ball_t *b) {
    return b->state == BALL_STIR || b->state == BALL_QUIET || b->state == BALL_RISE || b->state == BALL_QUESTION;
}

int ball_hint(const ball_t *b) {
    if (b->state != BALL_IDLE || b->t < b->cfg.hint_delay) return 0;
    return b->hint_short ? 2 : 1;
}

const char *ball_text(int i, bool english) {
    if (i < 0 || i >= BALL_ANSWERS) return "";
    return english ? ball_answers[i].en : ball_answers[i].zh;
}

size_t ball_result(const ball_t *b, bool english, const char *question, char *buf, size_t size) {
    if (!size) return 0;
    buf[0] = 0;
    if (b->asks <= 0 || b->last < 0) return 0;
    const char *a = ball_text(b->last, english);
    int n;
    if (question && question[0])
        n = english ? snprintf(buf, size, "You asked \xE2\x80\x9C%s\xE2\x80\x9D. Mystic Ball says: %s", question, a)
                    : snprintf(buf, size, "「%s」，答案球说：%s", question, a);
    else if (b->asks == 1)
        n = english ? snprintf(buf, size, "Mystic Ball says: %s", a) : snprintf(buf, size, "答案球说：%s", a);
    else
        n = english ? snprintf(buf, size, "Asked %d times. The last answer: %s", b->asks, a)
                    : snprintf(buf, size, "问了 %d 次，最后一个是：%s", b->asks, a);
    return n < 0 ? 0 : (size_t)n < size ? (size_t)n : size - 1;
}
