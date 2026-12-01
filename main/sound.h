// 声音的真机那层：开喇叭（24 kHz、5 毫秒一块，低延迟），把 sound_dsp 的合成引擎挂成一个合成声部。
// 有声音时才开着那个声部，静了 1 秒就让它停（功放跟着休息）；夜里（22:00–7:00）总音量减半。
// 这些函数都只从球任务调（命令队列是单写单读）。
#pragma once

#include <stdbool.h>

#include "sound_dsp.h"

/** 在 app_main 里调一次（板子的音频没开就顺手开）。失败了也照常跑，只是没声音。 */
void sound_start(void);
void sound_slosh(float energy, float speed);
/** 墨聚成字：gather 秒聚拢、聚浓，form 秒凝成字；之后那个音很轻地留着，直到 sound_ink_stop。 */
void sound_ink(float gather, float form);
void sound_ink_stop(bool fast);
/** 定住那一下的小气泡。 */
void sound_drop(void);
/** 散开（dur 秒）。 */
void sound_disperse(float dur);
void sound_tone(snd_tone_t tone, float delay);
void sound_pip(void);
void sound_glug(float strength);
void sound_silence(void);
/** 摇着到浮出时让功放一直开着，声音不用等它热起来（300 毫秒）。 */
void sound_hold_amp(bool on);
