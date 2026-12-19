#include "esp_sleep.h"
#include "esp_rtc_time.h"
#include "elfrun.h"
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <Preferences.h>
#include <esp_timer.h>
#include <nvs.h>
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

// 起動の確認の印（cdlaunch の ok = try）を OS が書く。shim の launcher::confirm() を呼ばないアプリでも、20 秒動き続けたら「正常に起動した」と見なす
// （呼ばないアプリは次の起動で「前回の起動を確認できませんでした」になり、自動起動が止まっていた）。
// esp_timer の 1 回きりのタイマー（内蔵 RAM は管理の数十バイトだけ・タスクは作らない）。コールバックは esp_timer のタスク（スタック 8KB）で
// NVS の C API だけを使う（Arduino の String・Preferences を使わない）。NVS の書き込みはライブラリ内の錠で直列になるので、アプリが同時に
// Preferences を書いても壊れない。アプリが confirm() を呼んでも同じ値（try）を書くだけで二重に困らない。
constexpr uint64_t kConfirmAfterUs = 20ULL * 1000 * 1000;
esp_timer_handle_t g_okTimer = nullptr;
void okCb(void *) {
  nvs_handle_t h;
  if (nvs_open("cdlaunch", NVS_READWRITE, &h) != ESP_OK) return;
  uint32_t t = 0, ok = 0;
  nvs_get_u32(h, "try", &t);
  bool haveOk = nvs_get_u32(h, "ok", &ok) == ESP_OK;
  if (t != 0 && (!haveOk || ok != t)) { nvs_set_u32(h, "ok", t); nvs_commit(h); }   // 同じ値なら書かない（NVS の書き込みを増やさない）
  nvs_close(h);
}
void startConfirmTimer() {
  esp_timer_create_args_t a = {};
  a.callback = okCb;
  a.dispatch_method = ESP_TIMER_TASK;
  a.name = "osok";
  if (esp_timer_create(&a, &g_okTimer) == ESP_OK) esp_timer_start_once(g_okTimer, kConfirmAfterUs);
}
void stopConfirmTimer() {
  if (!g_okTimer) return;
  esp_timer_stop(g_okTimer);
  esp_timer_delete(g_okTimer);
  g_okTimer = nullptr;
}
}  // namespace

// 要求は NVS（cdlaunch の osreq。形は src/osplan.h）に置く。RTC_NOINIT のメモリは esp_restart の後に残らなかった（2026-12-12 StopWatch 実機）
[[noreturn]] static void putReq(const String &v) {
  Preferences p;
  if (p.begin("cdlaunch", false)) {
    p.putString("osreq", v);
    p.putULong64("osrt", esp_rtc_get_time_us());   // 再起動の直前の RTC の時刻（起動にかかった時間を測る。main.cpp の osRunEarly）
    p.end();
  }
  fastRestart();
}
void request(const char *id, uint8_t where) { putReq(String((int)where) + "|" + id); }
void requestNet(const osplan::NetReq &n) { putReq(osplan::encodeNet(n).c_str()); }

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
  out = Req();
  std::string id;
  if (!osplan::decode(v.c_str(), out.where, id, &out.net)) return false;   // 壊れた要求・sha256 の無い Net は実行しない
  strncpy(out.id, id.c_str(), sizeof(out.id) - 1);
  return true;
}

bool appRunning() { return g_running; }

Result run(uint8_t *buf, size_t len, const char *id, const char *board, uint32_t stackBytes) {
  Result r;
  esp_elf_t elf;
  esp_elf_init(&elf);
  uint32_t t0 = millis();
  int rc = esp_elf_relocate(&elf, buf, len);
  r.relocMs = millis() - t0;
  heap_caps_free(buf);   // 再配置の後は ELF の元の像を参照しない（elfrun.h）。app_main の前に PSRAM を返す
  if (rc != 0) {
    esp_elf_deinit(&elf);
    r.err = String("読み込みの失敗（") + rc + "）";
    return r;
  }
  char a0[24], a1[16];
  strncpy(a0, id, sizeof(a0) - 1); a0[sizeof(a0) - 1] = 0;
  strncpy(a1, board, sizeof(a1) - 1); a1[sizeof(a1) - 1] = 0;
  char *argv[] = {a0, a1, nullptr};
  // 落ちたときに ELF の中の番地を引けるように、入口の番地を出す（tools/elfaddr.py が使う）
  Serial.printf("[os] elf entry=%p psram_free=%u\n", (void *)elf.entry, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));   // ELF の像を返した後の PSRAM の空き
  Serial.flush();
  g_running = true;
  startConfirmTimer();   // app_main に入ってから 20 秒で ok を書く
  uint32_t t1 = millis();
  if (stackBytes == 0) {   // 呼んだタスク（Arduino の loop のタスク）でそのまま動かす。別のスタックを内蔵 RAM に取らない
    r.rc = esp_elf_request(&elf, 0, 2, argv);
    r.runMs = millis() - t1;
    g_running = false;
    stopConfirmTimer();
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
    stopConfirmTimer();
    esp_elf_deinit(&elf);
    r.err = "タスクを作れません";
    return r;
  }
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  r.runMs = millis() - t1;
  g_running = false;
  stopConfirmTimer();
  r.rc = j.rc;
  esp_elf_deinit(&elf);
  return r;
}

}  // namespace elfrun
