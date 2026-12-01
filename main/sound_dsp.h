// 答案球的声音，全部合成（design/plan.md 3.3）。纯 C，主机测试见 test/test_sound.c。
// 真机上把 snd_render 挂成一个常驻的合成声部（yk_sfx_play_synth），在放音任务里每块调一次；别的任务用 snd_* 发命令，
// 命令进一个单写单读的无锁队列，下一块开头才生效。放音回调里不加锁、不分配、不等待。
//  - 摇着：一串大小不一的小气泡声（每个是很短、音高往上扬的一小下），摇得越凶冒得越密，底下垫一层很轻的水声
//  - 墨聚成字：一团打着旋的气声慢慢涌起来，越聚越窄、越低；凝成字那段窄成一个音（C5 + G5，带揉音），字清楚时
//    只剩这个音，之后很轻地留着，直到散开
//  - 定住：没有「咚」（墨没撞玻璃），一个小气泡，接一个玻璃似的音：是 = 往上两个音，说不准 = 一个音，否 = 一个往下滑的音
//  - 散开：一口往外散、越来越亮的气声，带几个四散的小气泡
//  - 气泡破了偶尔一声很轻的「噗」；液体换向时一个大一点的气泡「咕」
// 都按小喇叭设计：200 Hz 以下听不到，所以没有低频；峰值限在 ±0.95。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { SND_YES, SND_MAYBE, SND_NO } snd_tone_t;

#define SND_VOICES 24
#define SND_QUEUE  32

typedef struct {
    float b0, b1, b2, a1, a2, z1, z2;
} snd_biquad_t;

typedef struct {
    int kind;             // 0 空，1 正弦扫频，2 带通噪声，3 高通噪声（咔哒）
    float t;              // 开始了多久（秒）；负数是还在等
    float f, f1, ratio;   // 现在的频率、要扫到的频率、每个采样乘多少
    float glide;          // 扫频用多久
    float peak, dur, k;   // 包络：att 秒升到 peak，再按 k 指数衰减，dur 后结束
    float att;
    float q, phase;
    snd_biquad_t bq;
} snd_voice_t;

typedef struct {
    uint8_t type;
    float a, b;
} snd_cmd_t;

typedef struct {
    uint32_t rate;
    float dt;
    uint32_t rng;
    float master;
    // 哗啦
    snd_biquad_t slosh_bq;
    float slosh_gain, slosh_target, slosh_fc, slosh_smooth;
    float bubble_rate, bubble_amp;  // 每秒冒几个气泡声、多响
    // 墨聚成字那一层：带通噪声（越来越窄）加正弦
    bool ink_on;
    float ink_t, ink_g, ink_f, ink_lfo;            // 开始了多久、聚拢加聚浓多久、凝成字多久、打旋的相位
    float ink_ng, ink_ng_t, ink_tg, ink_tg_t;      // 气声、正弦的增益（现在的、这一块要到的）
    float ink_p1, ink_p2, ink_smooth, ink_release;
    snd_biquad_t ink_bq;
    snd_voice_t v[SND_VOICES];
    float pip_gap;
    // 命令队列：snd_* 写 head，snd_render 读 tail
    volatile uint32_t head, tail;
    snd_cmd_t q[SND_QUEUE];
} snd_t;

void snd_init(snd_t *s, uint32_t rate, uint32_t seed);

// ---- 发命令（同一时间只从一个任务发）
/** 摇的力度 0..1 和液体流速（像素每秒）。每帧发一次就行。 */
void snd_slosh(snd_t *s, float energy, float speed);
/** 墨聚成字：gather 秒聚拢、聚浓（气声涌起来、越来越窄），form 秒凝成字（窄成一个音）；之后那个音很轻地留着，
 *  直到 snd_ink_stop。 */
void snd_ink(snd_t *s, float gather, float form);
void snd_ink_stop(snd_t *s, bool fast);
/** 定住那一下：一个小气泡。 */
void snd_drop(snd_t *s);
/** 散开：dur 秒（0.3–2.4）。 */
void snd_disperse(snd_t *s, float dur);
/** 贴住以后的那个音，delay 秒以后响。 */
void snd_tone(snd_t *s, snd_tone_t tone, float delay);
void snd_pip(snd_t *s);
void snd_glug(snd_t *s, float strength);
/** 马上全停（扣下、离开）。 */
void snd_silence(snd_t *s);
/** 总音量 0..1（夜里 0.5）。 */
void snd_gain(snd_t *s, float master);

// ---- 放音任务里
/** 写 n 个采样（-1..1，覆盖 out）。 */
void snd_render(snd_t *s, float *out, size_t n);
/** 什么都听不见了（可以放功放休息）。 */
bool snd_idle(const snd_t *s);
