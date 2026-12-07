// SD と画面が同じ SPI バスを使う（sdstore.h の冒頭）ので、SD に触る処理と画面の描画は 1 本のロックで直列にする。
// いまは SD に触るのは主のループ（USB シリアルの命令・SD のアプリの読み取り）だけだが、別のタスクから触る機能を足しても壊れないように残す。再入できる（同じタスクが入れ子で取れる）。
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace sdlock {
inline SemaphoreHandle_t handle() {
  static SemaphoreHandle_t h = xSemaphoreCreateRecursiveMutex();
  return h;
}
struct Guard {
  Guard() { xSemaphoreTakeRecursive(handle(), portMAX_DELAY); }
  ~Guard() { xSemaphoreGiveRecursive(handle()); }
  Guard(const Guard &) = delete;
  Guard &operator=(const Guard &) = delete;
};
}  // namespace sdlock
