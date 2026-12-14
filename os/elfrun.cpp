#include "esp_sleep.h"
#include "esp_rtc_time.h"
#include "elfrun.h"
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <Preferences.h>
extern "C" {
#include "esp_elf.h"
}

namespace elfrun {

namespace {
volatile bool g_running = false;

struct Job {
  esp_elf_t *elf;
  int argc;
  char **argv;
  int rc;
  TaskHandle_t waiter;
};

void appTask(void *p) {
  Job *j = (Job *)p;
  j->rc = esp_elf_request(j->elf, 0, j->argc, j->argv);
  xTaskNotifyGive(j->waiter);
  vTaskDelete(nullptr);
}
}  // namespace

// 要求は NVS（cdlaunch の osreq = "<where>|<id>"）に置く。RTC_NOINIT のメモリは esp_restart の後に残らなかった（2026-12-12 StopWatch 実機）
void request(const char *id, uint8_t where) {
  Preferences p;
  if (p.begin("cdlaunch", false)) {
    p.putString("osreq", String((int)where) + "|" + id);
    p.putULong64("osrt", esp_rtc_get_time_us());   // 再起動の直前の RTC の時刻（起動にかかった時間を測る。main.cpp の osRunEarly）
    p.end();
  }
  fastRestart();
}

// 速い再起動: 1ms の deep sleep から起きる。ブートローダーは deep sleep から起きるときだけ像の検査（4MB の sha256）を飛ばすので
// （sdkconfig の BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP=1）、esp_restart より約 1.4 秒速い（2026-12-12 CoreS3 実測 boot=1536ms）
void fastRestart() {
  Serial.flush();
  esp_sleep_enable_timer_wakeup(1000);
  esp_deep_sleep_start();
}

bool take(Req &out) {
  Preferences p;
  if (!p.begin("cdlaunch", false)) return false;
  String v = p.isKey("osreq") ? p.getString("osreq", "") : String("");
  if (v.length()) p.remove("osreq");   // 1 回きり（実行中に落ちても、次の起動は一覧）
  p.end();
  int bar = v.indexOf('|');
  if (bar <= 0 || bar + 1 >= (int)v.length()) return false;
  out = Req();
  out.where = (uint8_t)v.substring(0, bar).toInt();
  strncpy(out.id, v.substring(bar + 1).c_str(), sizeof(out.id) - 1);
  return true;
}

bool appRunning() { return g_running; }

static Result runImpl(const uint8_t *buf, size_t len, const char *id, const char *board,
                      uint32_t stackBytes, int *returnValue) {
  Result r;
  esp_elf_t elf;
  esp_elf_init(&elf);
  uint32_t t0 = millis();
  int rc = esp_elf_relocate(&elf, buf, len);
  r.relocMs = millis() - t0;
  if (rc != 0) {
    if (returnValue) r.rc = rc;
    esp_elf_deinit(&elf);
    r.err = String("読み込みの失敗（") + rc + "）";
    return r;
  }
  char a0[24], a1[16];
  strncpy(a0, id, sizeof(a0) - 1); a0[sizeof(a0) - 1] = 0;
  strncpy(a1, board, sizeof(a1) - 1); a1[sizeof(a1) - 1] = 0;
  char *argv[] = {a0, a1, nullptr};
  // 落ちたときに ELF の中の番地を引けるように、入口の番地を出す（tools/elfaddr.py が使う）
  if (!returnValue) {
    Serial.printf("[os] elf entry=%p\n", (void *)elf.entry);
    Serial.flush();
  }
  g_running = true;
  uint32_t t1 = millis();
  if (stackBytes == 0) {   // 呼んだタスク（Arduino の loop のタスク）でそのまま動かす。別のスタックを内蔵 RAM に取らない
    r.rc = esp_elf_request_result(&elf, 0, 2, argv, returnValue);
    r.runMs = millis() - t1;
    g_running = false;
    esp_elf_deinit(&elf);
    return r;
  }
  Job j{&elf, 2, argv, 0, xTaskGetCurrentTaskHandle()};
  // スタックは内蔵 RAM の一番大きい塊から取らない（アプリが画面のフレームバッファなど大きな塊を最初に取るため。
  // 2026-12-12 StopWatch: 最大 172KB の塊から 32KB を取られ、ChaosHead の 153.6KB の画面が PSRAM へ落ちて 10% 遅くなった）。
  // 一番大きい塊を一時的に押さえてからタスクを作り、押さえを放す
  void *hold = heap_caps_malloc(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  BaseType_t ok = xTaskCreatePinnedToCore(appTask, "m5app", stackBytes, &j, 1, nullptr, 1);
  if (hold) heap_caps_free(hold);
  if (ok != pdPASS) ok = xTaskCreatePinnedToCore(appTask, "m5app", stackBytes, &j, 1, nullptr, 1);   // 他の塊に入らなければ、そのまま
  if (ok != pdPASS) {
    g_running = false;
    esp_elf_deinit(&elf);
    r.err = "タスクを作れません";
    return r;
  }
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  r.runMs = millis() - t1;
  g_running = false;
  r.rc = j.rc;
  esp_elf_deinit(&elf);
  return r;
}

Result run(const uint8_t *buf, size_t len, const char *id, const char *board, uint32_t stackBytes) {
  return runImpl(buf, len, id, board, stackBytes, nullptr);
}

Returned runReturning(const uint8_t *buf, size_t len, const char *id, const char *board) {
  Returned result;
  result.loader = runImpl(buf, len, id, board, 0, &result.appCode);
  result.returned = result.loader.err.isEmpty() && result.loader.rc == 0;
  return result;
}

}  // namespace elfrun
