// M5OS（試作 A）: 常駐する OS の中で、Wi-Fi から取った ELF アプリを PSRAM に読み込んで実行し、終わったら OS へ戻る。
// 設計: docs/os.md。今はランチャーの 1 アプリとして入る（shim でランチャーへ戻れる。区画表は変えない）。
// 操作（USB シリアル 115200）:
//   run <url> [id] ELF を取って実行（時間・メモリを出す）。id は素材の取り寄せ先（cdenv）に使う。省略時は URL のファイル名から
//   seturl <url>   ボタン A／画面のタップで実行する ELF の URL を NVS（m5os/url）へ
//   bench          同じ計測を OS（フラッシュの上のコード）で行う（アプリの結果と比べる）
//   sym <name>     公開の記号の表を引く
//   mem            メモリの空き
//   back           ランチャーへ戻る
#include <M5Unified.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
extern "C" {
#include "esp_elf.h"
}
#include "launcher_shim.h"
#include "launcher_env.h"
#include "launcher_wifi.h"
#include "elfsym.h"
#include "../src/store.h"   // ランチャーと同じ cdenv の書き方（envstore::publish）
#include "bench/bench.h"

#ifndef M5OS_VERSION
#define M5OS_VERSION "0.0.1"
#endif

namespace {

const char *boardName() { return M5.getBoard() == m5::board_t::board_M5StackCoreS3 || M5.getBoard() == m5::board_t::board_M5StackCoreS3SE ? "cores3" : "stopwatch"; }

String lastLine1 = "ボタン A / タップで実行", lastLine2;

void screen(const String &title, const String &l1 = "", const String &l2 = "") {
  auto &d = M5.Display;
  d.fillScreen(TFT_BLACK);
  d.setTextDatum(middle_center);
  d.setFont(&fonts::lgfxJapanGothic_24);
  d.setTextColor(TFT_YELLOW);
  d.drawString("M5OS " M5OS_VERSION, d.width() / 2, d.height() / 2 - 70);
  d.setTextColor(TFT_WHITE);
  d.drawString(title, d.width() / 2, d.height() / 2 - 20);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.setTextColor(TFT_LIGHTGREY);
  if (l1.length()) d.drawString(l1, d.width() / 2, d.height() / 2 + 20);
  if (l2.length()) d.drawString(l2, d.width() / 2, d.height() / 2 + 46);
}

void mem(const char *tag) {
  Serial.printf("[mem] %s psram free %u largest %u / internal free %u largest %u\n", tag,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

bool wifiUp() {
  if (WiFi.status() == WL_CONNECTED) return true;
  launcher::Net n = launcher::readNet();
  if (!n.ssid.length()) { Serial.println("[wifi] 設定がありません（cdwifi）"); return false; }
  WiFi.mode(WIFI_STA);
  bool hasS = n.ssid2.length() > 0, pVis = false, sVis = false;
  if (hasS) {
    int k = WiFi.scanNetworks(false, false);
    for (int i = 0; i < k; i++) { String s = WiFi.SSID(i); if (s == n.ssid) pVis = true; if (s == n.ssid2) sVis = true; }
    WiFi.scanDelete();
  }
  int used = launcher::wifi::connectInOrder(launcher::wifi::order(hasS, pVis, sVis), [&](int w) {
    if (w == launcher::wifi::Secondary) { WiFi.disconnect(false, false); delay(100); WiFi.begin(n.ssid2.c_str(), n.pass2.c_str()); }
    else WiFi.begin(n.ssid.c_str(), n.pass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) delay(50);
    return WiFi.status() == WL_CONNECTED;
  });
  Serial.printf("[wifi] %s\n", used >= 0 ? WiFi.localIP().toString().c_str() : "失敗");
  return used >= 0;
}

// URL の中身を PSRAM（4 バイト境界）へ取る。成功で buf・len を返す（呼び出し側が heap_caps_free）
bool fetch(const String &url, uint8_t *&buf, size_t &len, String &err) {
  buf = nullptr; len = 0;
  if (!wifiUp()) { err = "Wi-Fi"; return false; }
  WiFiClient plain;
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(plain, url)) { err = "URL"; return false; }
  int code = http.GET();
  if (code != 200) { err = String("HTTP ") + code; http.end(); return false; }
  int total = http.getSize();
  if (total <= 0 || total > 6 * 1024 * 1024) { err = String("大きさ ") + total; http.end(); return false; }
  buf = (uint8_t *)heap_caps_aligned_alloc(4, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) { err = "メモリ"; http.end(); return false; }
  WiFiClient *s = http.getStreamPtr();
  size_t got = 0;
  uint32_t last = millis();
  while (got < (size_t)total) {
    size_t a = s->available();
    if (a) {
      int r = s->readBytes(buf + got, min(a, (size_t)total - got));
      if (r > 0) { got += r; last = millis(); }
    } else if (!http.connected() || millis() - last > 10000) break;
    else delay(1);
  }
  http.end();
  if (got != (size_t)total) { heap_caps_free(buf); buf = nullptr; err = "途中で切れた"; return false; }
  len = got;
  return true;
}

// アプリの id: 指定が無ければ URL のファイル名の最初の「-」「.」の前（chaoshead-stopwatch.elf → chaoshead）
String idFromUrl(const String &url) {
  String f = url.substring(url.lastIndexOf('/') + 1);
  int cut = f.length();
  int a = f.indexOf('-'), b = f.indexOf('.');
  if (a > 0 && a < cut) cut = a;
  if (b > 0 && b < cut) cut = b;
  return f.substring(0, cut);
}

// ランチャーが起動の直前に書くのと同じ環境（cdenv）を、ELF アプリのために書く（素材の取り寄せ先 abase が、そのアプリの id になる）
void publishEnv(const String &id) {
  launcher::Net n = launcher::readNet();
  bool net = n.ssid.length() && n.url.length() && n.key.length();
  envstore::publish(boardName(), "m5os-" M5OS_VERSION, false, net, id, n.url);
}

void runUrl(const String &url, String id = "") {
  if (!id.length()) id = idFromUrl(url);
  Serial.printf("[run] %s (id %s)\n", url.c_str(), id.c_str());
  screen("取得中", url.substring(url.lastIndexOf('/') + 1));
  mem("before");
  size_t psBefore = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), inBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  uint8_t *buf; size_t len; String err;
  uint32_t t0 = millis();
  if (!fetch(url, buf, len, err)) { Serial.printf("[run] 取得の失敗: %s\n", err.c_str()); lastLine1 = "取得の失敗: " + err; lastLine2 = ""; screen("失敗", lastLine1); return; }
  uint32_t tFetch = millis() - t0;
  uint8_t sha[32];
  mbedtls_sha256(buf, len, sha, 0);
  char hex[17]; for (int i = 0; i < 8; i++) sprintf(hex + i * 2, "%02x", sha[i]);
  Serial.printf("[run] fetched %u B in %u ms (%.2f MB/s) sha256 %s…\n", (unsigned)len, (unsigned)tFetch, tFetch ? len / 1048.576 / tFetch : 0.0, hex);
  publishEnv(id);
  esp_elf_t elf;
  esp_elf_init(&elf);
  uint32_t t1 = millis();
  int rc = esp_elf_relocate(&elf, buf, len);
  uint32_t tReloc = millis() - t1;
  heap_caps_free(buf);
  if (rc != 0) {
    Serial.printf("[run] relocate 失敗 %d（足りない記号はログの上）\n", rc);
    esp_elf_deinit(&elf);
    lastLine1 = String("読み込みの失敗 ") + rc; lastLine2 = ""; screen("失敗", lastLine1);
    return;
  }
  Serial.printf("[run] relocated in %u ms\n", (unsigned)tReloc);
  mem("loaded");
  char a0[] = "app", a1[16];
  strncpy(a1, boardName(), sizeof(a1));
  char *argv[] = {a0, a1, nullptr};
  uint32_t t2 = millis();
  rc = esp_elf_request(&elf, 0, 2, argv);
  uint32_t tRun = millis() - t2;
  esp_elf_deinit(&elf);
  size_t psAfter = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), inAfter = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  Serial.printf("[run] app returned rc=%d after %u ms. leak psram %d B internal %d B\n", rc, (unsigned)tRun,
                (int)psBefore - (int)psAfter, (int)inBefore - (int)inAfter);
  mem("after");
  lastLine1 = String("取得 ") + tFetch + "ms・読込 " + tReloc + "ms";
  lastLine2 = String("戻った・残り ") + ((int)psBefore - (int)psAfter) + "B";
  screen("OS に戻りました", lastLine1, lastLine2);
}

void runBench() {
  uint32_t t0 = micros();
  uint32_t r = bench::cpu(2000000);
  uint32_t cpuUs = micros() - t0;
  uint32_t drawUs = bench::draw(M5.Display, 60);
  Serial.printf("[bench] os cpu %u us (r=%u) draw60 %u us (%.1f fps)\n", (unsigned)cpuUs, (unsigned)r, (unsigned)drawUs, drawUs ? 60e6 / drawUs : 0.0);
  screen("OS の計測", String("cpu ") + cpuUs / 1000 + "ms", String("描画 ") + (drawUs ? 60e6 / drawUs : 0.0) + " fps");
}

String savedUrl() {
  Preferences p;
  String u;
  if (p.begin("m5os", true)) { u = p.getString("url", ""); p.end(); }
  return u;
}

void command(String line) {
  line.trim();
  if (line.startsWith("run ")) { String a = line.substring(4); int sp = a.indexOf(' '); if (sp > 0) runUrl(a.substring(0, sp), a.substring(sp + 1)); else runUrl(a); }
  else if (line == "run") { String u = savedUrl(); if (u.length()) runUrl(u); else Serial.println("seturl を先に"); }
  else if (line.startsWith("seturl ")) { Preferences p; if (p.begin("m5os", false)) { p.putString("url", line.substring(7)); p.end(); } Serial.println("ok"); }
  else if (line == "bench") runBench();
  else if (line.startsWith("sym ")) { String n = line.substring(4); Serial.printf("%s = 0x%08x\n", n.c_str(), (unsigned)m5os::findExport(n.c_str())); }
  else if (line == "mem") mem("now");
  else if (line == "back") launcher::back();
  else if (line.length()) Serial.println("? run <url> | run | seturl <url> | bench | sym <name> | mem | back");
}

}  // namespace

void setup() {
  launcher::begin("m5os", M5OS_VERSION);
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setBrightness(160);
  Serial.begin(115200);
  Serial.printf("[m5os] %s board=%s exports=%u\n", M5OS_VERSION, boardName(), (unsigned)m5os::exportCount());
  mem("boot");
  launcher::confirm();
  screen("待機中", lastLine1, String("公開の記号 ") + m5os::exportCount());
}

void loop() {
  M5.update();
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { if (line.length()) command(line); line = ""; }
    else if (line.length() < 300) line += c;
  }
  bool tap = M5.Touch.getCount() && M5.Touch.getDetail().wasClicked();
  if (M5.BtnA.wasClicked() || tap) { String u = savedUrl(); if (u.length()) runUrl(u); else screen("URL が未設定", "USB で seturl <url>"); }
  if (M5.BtnB.wasHold()) launcher::back();
  delay(5);
}
