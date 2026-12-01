#include "layout.h"

#include <math.h>
#include <string.h>

#define MAX_TOK 32

typedef struct {
    const char *at[MAX_TOK];
    int len[MAX_TOK];
    int n;
} toks_t;

/** 切成字（中文：一个 UTF-8 字符一个）或词（按空格）。 */
static void split(const char *text, bool cjk, toks_t *t) {
    t->n = 0;
    const char *p = text;
    while (*p && t->n < MAX_TOK) {
        if (cjk) {
            int l = 1;
            const unsigned char c = (unsigned char)*p;
            if (c >= 0xF0) l = 4;
            else if (c >= 0xE0) l = 3;
            else if (c >= 0xC0) l = 2;
            for (int k = 1; k < l; k++)
                if (!p[k]) l = k;
            t->at[t->n] = p, t->len[t->n] = l, t->n++;
            p += l;
        } else {
            while (*p == ' ') p++;
            if (!*p) break;
            const char *s = p;
            while (*p && *p != ' ') p++;
            t->at[t->n] = s, t->len[t->n] = (int)(p - s), t->n++;
        }
    }
}

/** 把第 a 到 b−1 个拼成一行。 */
static void join(const toks_t *t, int a, int b, bool cjk, char *out) {
    size_t n = 0;
    for (int i = a; i < b; i++) {
        if (!cjk && i > a && n + 1 < LAY_LINE_BYTES) out[n++] = ' ';
        const size_t l = (size_t)t->len[i];
        if (n + l >= LAY_LINE_BYTES) break;
        memcpy(out + n, t->at[i], l);
        n += l;
    }
    out[n] = 0;
}

void lay_answer(const char *text, bool cjk, int max_w, lay_measure_fn measure, void *ctx, lay_result_t *out) {
    static const int sizes[3] = {24, 22, 20};
    toks_t t;
    split(text, cjk, &t);
    memset(out, 0, sizeof(*out));
    if (!t.n) return;
    lay_result_t fallback = {0};
    for (int si = 0; si < 3; si++) {
        const int size = sizes[si], lh = (int)lroundf((float)size * 1.36f);
        const int max_n = t.n < LAY_LINES ? t.n : LAY_LINES;
        for (int n = 1; n <= max_n; n++) {
            // 断法：n = 1 一种；n = 2 断在 b1；n = 3 断在 b1 < b2。挑最宽那行最窄的
            int best_w = 1 << 30, best_b1 = 0, best_b2 = 0;
            const int b1_max = n >= 2 ? t.n - (n - 1) : 0;
            for (int b1 = n >= 2 ? 1 : t.n; b1 <= (n >= 2 ? b1_max : t.n); b1++) {
                const int b2_from = n == 3 ? b1 + 1 : t.n, b2_to = n == 3 ? t.n - 1 : t.n;
                for (int b2 = b2_from; b2 <= b2_to; b2++) {
                    const int cut[4] = {0, n >= 2 ? b1 : t.n, n == 3 ? b2 : t.n, t.n};
                    int wmax = 0;
                    for (int i = 0; i < n; i++) {
                        char line[LAY_LINE_BYTES];
                        join(&t, cut[i], cut[i + 1], cjk, line);
                        const int w = measure(line, size, ctx);
                        if (w > wmax) wmax = w;
                    }
                    if (wmax < best_w) best_w = wmax, best_b1 = cut[1], best_b2 = cut[2];
                }
            }
            lay_result_t r = {.size = size, .lh = lh, .n = n, .y0 = -(float)((n - 1) * lh) / 2.f, .w = best_w,
                              .fit = best_w <= max_w};
            const int cut[4] = {0, n >= 2 ? best_b1 : t.n, n == 3 ? best_b2 : t.n, t.n};
            for (int i = 0; i < n; i++) join(&t, cut[i], cut[i + 1], cjk, r.lines[i]);
            if (r.fit) {
                *out = r;
                return;
            }
            fallback = r;  // 最后留下的是 20 号、行数最多的那种
        }
    }
    *out = fallback;
}
