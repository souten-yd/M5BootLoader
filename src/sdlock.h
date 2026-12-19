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
// 既定は時間切れなしで待つ（主のループ・USB の命令・アプリの読み込みは、ロックなしで SD・画面に触ると壊れるので、取れるまで待つしかない。
// 持ち主は 1 ブロックごとに放す短い区間だけ）。裏のタスク（セーブの同期）が「待ちすぎたら諦めて失敗にできる」場所は、ms を渡して ok() を見る。
// 時間切れしたら理由をログに出す（ロックを持ったまま固まった持ち主を見つけやすくする）。ロックを取れていないときは放さない
struct Guard {
  explicit Guard(uint32_t ms = 0xFFFFFFFFu) {
    taken = xSemaphoreTakeRecursive(handle(), ms == 0xFFFFFFFFu ? portMAX_DELAY : pdMS_TO_TICKS(ms)) == pdTRUE;
    if (!taken) Serial.printf("[sdlock] %ums 待っても取れません\n", (unsigned)ms);
  }
  ~Guard() { if (taken) xSemaphoreGiveRecursive(handle()); }
  bool ok() const { return taken; }
  bool taken = false;
  Guard(const Guard &) = delete;
  Guard &operator=(const Guard &) = delete;
};
}  // namespace sdlock
