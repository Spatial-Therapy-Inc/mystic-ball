// 给答案排字（design/plan.md 2.4，和原型 mystic-ball-design/prototype.html 的 layoutInk 一样的排法）：墨聚成字没有框，字就在
// 液体正中，每行不超过 max_w。纯 C：量字宽交给调用的人（真机用共享字体，主机测试用假的宽度），主机测试见
// test/test_layout.c。先试 24 号，放不下 22、20；每个字号先试行数少的；同样的行数里挑最宽那行最窄的断法。
#pragma once

#include <stdbool.h>

#define LAY_LINES 3
#define LAY_LINE_BYTES 64

/** 这段字用 px 号字有多宽（像素）。 */
typedef int (*lay_measure_fn)(const char *text, int px, void *ctx);

typedef struct {
    int size;   // 字号
    int lh;     // 行高
    int n;      // 几行
    float y0;   // 第一行的中线，相对字块中心（往下为正）：几行一起上下居中
    int w;      // 最宽那行多宽
    char lines[LAY_LINES][LAY_LINE_BYTES];
    bool fit;   // 每行都不超过 max_w；放不下时也给出 20 号最好的那种
} lay_result_t;

/** text：答案；cjk：按字断（中文），否则按词断；max_w：一行最宽多少像素。 */
void lay_answer(const char *text, bool cjk, int max_w, lay_measure_fn measure, void *ctx, lay_result_t *out);
