#!/usr/bin/env bash
# 答案球的主机测试（不要设备，不要 ESP-IDF）：液体、玩法、墨聚成字、液体惯性、排字、颗粒气泡、遮罩、声音。
set -euo pipefail
cd "$(dirname "$0")"
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
CC=(cc -std=c11 -Wall -Wextra -Werror -O1)
"${CC[@]}" -o "$OUT/test_liquid" test_liquid.c ../main/liquid.c -lm
"${CC[@]}" -o "$OUT/test_ball" test_ball.c ../main/ball.c
"${CC[@]}" -o "$OUT/test_ink" test_ink.c ../main/ink.c -lm
"${CC[@]}" -o "$OUT/test_slosh" test_slosh.c ../main/slosh.c -lm
"${CC[@]}" -o "$OUT/test_layout" test_layout.c ../main/layout.c ../main/ball.c -lm
"${CC[@]}" -o "$OUT/test_motes" test_motes.c ../main/motes.c -lm
"${CC[@]}" -o "$OUT/test_mask" test_mask.c ../main/mask.c -lm
"${CC[@]}" -o "$OUT/test_sound" test_sound.c ../main/sound_dsp.c -lm
for t in liquid ball ink slosh layout motes mask sound; do "$OUT/test_$t"; done
