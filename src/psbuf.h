// 大きな作業用の静的バッファ（4KB 以上）。M5OS では PSRAM に初めて使うときに取る（内蔵 RAM をアプリに空けるため。docs/os.md 3 章）。
// ランチャーは従来どおり内蔵 RAM の静的な配列。使い方: PSBUF(buf, 4096); … buf の大きさは buf_n
#pragma once
#include <esp_heap_caps.h>
#include <stddef.h>
#include <stdint.h>
#if defined(M5OS)
template <size_t N>
struct PsBuf {
  uint8_t *p = nullptr;
  uint8_t *get() {
    if (!p) p = (uint8_t *)heap_caps_malloc(N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p;
  }
  operator uint8_t *() { return get(); }
};
#define PSBUF(name, N) \
  static constexpr size_t name##_n = (N); \
  static PsBuf<(N)> name##_box; \
  uint8_t *name = name##_box.get()
#else
#define PSBUF(name, N) \
  static constexpr size_t name##_n = (N); \
  static uint8_t name[N]
#endif
