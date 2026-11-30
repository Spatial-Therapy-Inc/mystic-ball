#!/usr/bin/env bash
# 答案球的主机测试（不要设备，不要 ESP-IDF）。
set -euo pipefail
cd "$(dirname "$0")"
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
cc -std=c11 -Wall -Wextra -Werror -O1 -o "$OUT/test_liquid" test_liquid.c ../main/liquid.c -lm
"$OUT/test_liquid"
