#include "sound.h"

#include <math.h>
#include <time.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "yaykit_speak.h"

static const char *TAG = "mystic-ball";

static snd_t s_snd;
static bool s_ok;
static yk_sfx_id_t s_voice;
static volatile int s_idle_blocks;
static float s_last_energy = -1;
static int64_t s_gain_checked;

/** 放音任务里每 5 毫秒一块；静了 200 块（1 秒）就结束这个声部，下次有声音再开。 */
static bool render(float *out, size_t n, const yk_sfx_block_t *blk, void *ctx) {
    (void)blk;
    snd_t *s = ctx;
    snd_render(s, out, n);
    if (!snd_idle(s)) {
        s_idle_blocks = 0;
        return true;
    }
    return ++s_idle_blocks < 200;
}

/** 夜里（22:00–7:00）总音量减半；一分钟看一次钟。 */
static void night(void) {
    const int64_t now = esp_timer_get_time();
    if (s_gain_checked && now - s_gain_checked < 60000000) return;
    s_gain_checked = now;
    const time_t t = time(NULL);
    struct tm lt;
    localtime_r(&t, &lt);
    const bool late = t > 1700000000 && (lt.tm_hour >= 22 || lt.tm_hour < 7);  // 钟还没对过就不管
    snd_gain(&s_snd, late ? .5f : 1.f);
}

/** 发了命令以后：那个声部没开着就开一个。 */
static void ensure(void) {
    if (!s_ok) return;
    night();
    if (s_voice > 0 && yk_sfx_playing(s_voice)) return;
    s_idle_blocks = 0;
    s_voice = yk_sfx_play_synth(render, &s_snd, &(yk_sfx_opts_t){.gain = 1.f, .no_duck = true});
}

void sound_start(void) {
    const esp_err_t err = yk_speak_init_cfg(&(yk_speak_config_t){.rate = 24000, .block_ms = 5});
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "喇叭没起来（%s），照常跑，只是没声音", esp_err_to_name(err));
        return;
    }
    snd_init(&s_snd, yk_speak_rate(), esp_random());
    s_ok = true;
}

void sound_slosh(float energy, float speed) {
    if (!s_ok) return;
    // 只在变了的时候发，不然静着时每帧一条命令，声部就永远停不下来
    const float e = energy < .005f ? 0 : energy;
    if (fabsf(e - s_last_energy) < .01f && !(e == 0 && s_last_energy != 0)) return;
    s_last_energy = e;
    snd_slosh(&s_snd, e, speed);
    if (e > 0) ensure();
}

void sound_ink(float gather, float form) {
    if (!s_ok) return;
    snd_ink(&s_snd, gather, form);
    ensure();
}

void sound_ink_stop(bool fast) {
    if (s_ok) snd_ink_stop(&s_snd, fast);
}

void sound_drop(void) {
    if (!s_ok) return;
    snd_drop(&s_snd);
    ensure();
}

void sound_disperse(float dur) {
    if (!s_ok) return;
    snd_disperse(&s_snd, dur);
    ensure();
}

void sound_tone(snd_tone_t tone, float delay) {
    if (!s_ok) return;
    snd_tone(&s_snd, tone, delay);
    ensure();
}

void sound_pip(void) {
    if (!s_ok) return;
    snd_pip(&s_snd);
    ensure();
}

void sound_glug(float strength) {
    if (!s_ok) return;
    snd_glug(&s_snd, strength);
    ensure();
}

void sound_silence(void) {
    if (!s_ok) return;
    snd_silence(&s_snd);
    s_last_energy = 0;
}

void sound_hold_amp(bool on) {
    if (s_ok) yk_speak_hold_amp(on);
}
