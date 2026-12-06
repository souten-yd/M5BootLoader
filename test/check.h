// 最小の試験の枠（外部の部品なし）。失敗したら理由を出して、終了コードを 1 にする。
#pragma once
#include <cstdio>
#include <cstdlib>
static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                    \
  do {                                                              \
    if (c) g_pass++;                                                \
    else { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } \
  } while (0)
#define SECTION(n) printf("[%s]\n", n)
#define DONE() do { printf("%s: %d 合格 / %d 失敗\n", __FILE__, g_pass, g_fail); return g_fail ? 1 : 0; } while (0)
