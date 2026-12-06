// SD と画面が同じ SPI バスを使う（sdstore.h の冒頭）ので、SD に触る処理と画面の描画は 1 本のロックで直列にする。
// Wi-Fi 転送の HTTP は別のタスクで動くため、描画（pushSprite）と SD の読み書きが同時に走らないようにする。再入できる（同じタスクが入れ子で取れる）。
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
