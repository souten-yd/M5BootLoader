// 素材（絵・音・ステージ）を、SD・ストリーミング・本体（埋め込み）のどれから読むか自動で決める共通の部品。設計: docs/app-guide.md 4 章。
// 使い方（これだけ）:
//     static const launcher::assets::Builtin kBuiltin[] = {{"logo.bin", kLogo, sizeof(kLogo)}, ...};   // 基本の素材（無くても動く道）
//     launcher::assets::begin("myapp", kBuiltin, sizeof(kBuiltin) / sizeof(kBuiltin[0]));              // setup() で 1 回
//     uint32_t n; if (launcher::assets::size("logo.bin", n)) launcher::assets::read("logo.bin", 0, buf, n);
// 道の順は launcher_plan.h（SD があれば SD → net ならストリーミング → 本体）。起動したときにランチャーが書いた環境（launcher_env.h）で決まる。
// 途中の道が失敗したら次へ進む。Wi-Fi への接続は、ストリーミングが要るときに部品が行う（時間切れあり・失敗してもしばらく試さない）。
// 照合（sha256・CRC32）はアプリが manifest で確かめる（部品は大きさだけ照合する）。値（鍵・パスワード）はログに出さない。
// CoreS3 の SD は画面と同じ SPI: SPI.begin(36,35,37,4)・SD.begin(4,SPI,20000000) は 1 度だけ。SPI.end() は呼ばない。読む前に画面の転送を終わらせる。
#pragma once
#include <Arduino.h>
#include <FS.h>
#include <HTTPClient.h>
#include <M5Unified.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <string.h>
#include "launcher_chain.h"
#include "launcher_env.h"
#include "launcher_plan.h"
#include "launcher_wifi.h"

namespace launcher {
namespace assets {

struct Builtin {
  const char *path;
  const uint8_t *data;
  uint32_t size;
};

// 裏のタスクで Wi-Fi から大きな物を取るとき、受け取りの合間に譲るタスク（setYieldTask で決める。そのタスクの読みだけ 4KB ごとに 1 tick 休む＝同じコアの loop を止めない）
inline TaskHandle_t &yieldTask() { static TaskHandle_t t = nullptr; return t; }
inline void setYieldTask(TaskHandle_t t) { yieldTask() = t; }
namespace detail {

inline String norm(const char *path) {   // 先頭の / を除く
  while (*path == '/') path++;
  return String(path);
}
inline bool safe(const String &p) { return p.length() && p.indexOf("..") < 0; }

// ---- SD（/apps/<id>/data/<path>）
struct SdSource : Source, Sink {
  String root;   // "/apps/<id>/data/"
  bool mounted() {
    if (SD.cardType() != CARD_NONE) return true;
    static bool spiDone = false;   // 1 度だけ。SPI.end() は呼ばない（画面と共有のバス）
    if (!spiDone) { SPI.begin(36, 35, 37, 4); spiDone = true; }
    return SD.begin(4, SPI, 20000000) && SD.cardType() != CARD_NONE;
  }
  static void quiesce() { M5.Display.waitDMA(); M5.Display.endWrite(); }
  bool size(const char *path, uint32_t &n) override {
    String p = norm(path);
    if (!safe(p)) return false;
    quiesce();
    if (!mounted()) return false;
    File *f = openCached(root + p);
    if (!f) return false;
    n = (uint32_t)f->size();
    return true;
  }
  // 開いたファイルを 1 つ持ち続ける（2026-12-12）。音楽のように同じファイルを少しずつ読むとき、毎回の open（フォルダをたどる）をやめる
  File cf;
  String cpath;
  File *openCached(const String &full) {
    if (cf && cpath == full) return &cf;
    if (cf) cf.close();
    cpath = "";
    cf = SD.open(full.c_str());
    if (!cf || cf.isDirectory()) { if (cf) cf.close(); return nullptr; }
    cpath = full;
    return &cf;
  }
  void dropCached() { if (cf) cf.close(); cpath = ""; }
  bool read(const char *path, uint32_t off, void *out, size_t n) override {
    String p = norm(path);
    if (!safe(p)) return false;
    quiesce();
    if (!mounted()) return false;
    File *fp = openCached(root + p);
    if (!fp) return false;
    File &f = *fp;
    bool ok = (uint32_t)f.size() >= off + n && (f.position() == off || f.seek(off));
    if (ok) {
      size_t done = 0;
      while (done < n) {
        int r = f.read((uint8_t *)out + done, n - done);
        if (r <= 0) break;
        done += r;
      }
      ok = done == n;
    }
    if (!ok) dropCached();   // 読めなかったら次は開き直す
    return ok;
  }
  // HTTP で取った全体を残す（一時名へ書いて改名。途中で切れた欠けファイルを正しいものと誤らない）
  bool put(const char *path, const void *data, uint32_t n) override {
    String p = norm(path);
    if (!safe(p)) return false;
    quiesce();
    if (!mounted()) return false;
    dropCached();   // 書き換える前に、持っているファイルを閉じる
    String full = root + p, tmp = full + ".part";
    for (int i = 1; i < (int)full.length(); i++)   // 途中のフォルダを作る
      if (full[i] == '/') SD.mkdir(full.substring(0, i).c_str());
    File f = SD.open(tmp.c_str(), FILE_WRITE);
    if (!f) return false;
    bool ok = f.write((const uint8_t *)data, n) == n;
    f.close();
    if (ok) { SD.remove(full.c_str()); ok = SD.rename(tmp.c_str(), full.c_str()); }
    if (!ok) SD.remove(tmp.c_str());
    return ok;
  }
};

// ---- ストリーミング（<abase>/<path>。機器の鍵で Bearer）
struct HttpSource : Source {
  String base, ssid, pass, ssid2, pass2, key;   // ssid2/pass2 = 予備の接続先（無ければ空）
  uint32_t failUntil = 0;   // Wi-Fi が繋がらなかったら、しばらく試さない（読むたびに待たない）
  String szPath;
  uint32_t szVal = 0;
  bool szOk = false;

  bool online() {
    if (WiFi.status() == WL_CONNECTED) return true;
    if (failUntil && (int32_t)(millis() - failUntil) < 0) return false;
    WiFi.mode(WIFI_STA);
    // 近道（2026-12-13）: 前につながった接続先のチャンネルと BSSID（NVS cdwfast。shim が書く）へ直接つなぐ。全チャンネルを探さない（StopWatch で 7.2 秒かかっていた）。
    // 4 秒でつながらなければ（親機のチャンネルが変わったなど）、下のふつうの探し方へ。
    // 近道はプライマリだけ（予備で入った記録で近道すると「両方見えるならプライマリ」の規則を飛ばす）・起動後の最初の 1 回だけ（圏外で読むたびに 4 秒を足さない）。
    // 失敗したら記録を消す（2026-12-13 レビュー）
    static bool fastTried = false;
    if (!fastTried) { fastTried = true; Preferences fp;String fs;uint8_t fb[6]={};uint8_t fch=0;
     if (fp.begin("cdwfast", true)) { fs = fp.getString("ssid", ""); fch = fp.getUChar("ch", 0); if (fp.getBytes("bssid", fb, 6) != 6) fch = 0; fp.end(); }
     if (fch && fs.length() && fs == ssid) {
       WiFi.setScanMethod(WIFI_FAST_SCAN);
       WiFi.begin(ssid.c_str(), pass.c_str(), fch, fb);
       uint32_t t0 = millis();
       while (WiFi.status() != WL_CONNECTED && millis() - t0 < 4000) delay(20);
       if (WiFi.status() == WL_CONNECTED) { Serial.printf("[shim] wifi: fast %lums\n", (unsigned long)(millis() - t0)); failUntil = 0; return true; }
       Serial.println("[shim] wifi: fast failed");
       if (fp.begin("cdwfast", false)) { fp.clear(); fp.end(); }
       WiFi.disconnect(false, false); delay(100);
     }}
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    // 予備があるときだけスキャンして順を決める（shim/launcher_wifi.h。ランチャーの ctl::wifiConnect と同じ規則）。アプリは止まっているので 1 回ずつ 10 秒
    bool hasS = ssid2.length() > 0, pVis = false, sVis = false;
    if (hasS) {
      int n = WiFi.scanNetworks(false, false);
      for (int i = 0; i < n; i++) { String s = WiFi.SSID(i); if (s == ssid) pVis = true; if (s == ssid2) sVis = true; }
      WiFi.scanDelete();
    }
    int used = launcher::wifi::connectInOrder(launcher::wifi::order(hasS, pVis, sVis), [&](int w) {
    if (WiFi.status() != WL_CONNECTED && w == launcher::wifi::Secondary) { WiFi.disconnect(false, false); delay(100); }   // 失敗したプライマリの再試行を止めてから
      if (w == launcher::wifi::Secondary) WiFi.begin(ssid2.c_str(), pass2.c_str()); else WiFi.begin(ssid.c_str(), pass.c_str());
      uint32_t t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) delay(50);
      return WiFi.status() == WL_CONNECTED;
    });
    if (used >= 0) Serial.printf("[shim] wifi: %s\n", used == launcher::wifi::Secondary ? "secondary" : "primary");
    if (WiFi.status() == WL_CONNECTED) {
      failUntil = 0;
      if (WiFi.SSID() == ssid) {Preferences fp; if (fp.begin("cdwfast", false)) { const uint8_t *b = WiFi.BSSID(); fp.putString("ssid", WiFi.SSID()); fp.putUChar("ch", uint8_t(WiFi.channel())); if (b) fp.putBytes("bssid", b, 6); fp.end(); }}   // 次の近道のために覚える（パスワードは書かない）
      return true;
    }
    failUntil = millis() + 30000;
    return false;
  }
  // 1 回の GET。Range の指定があれば付ける。code と、Content-Range の全体の大きさ（あれば）を返す。ボディは out へ n バイトまで（off 0 で 200 が返ったら先頭から）
  bool get(const String &p, bool ranged, uint32_t from, uint32_t to, uint32_t skipOnFull, uint8_t *out, size_t n, uint32_t *total) {
    if (!online()) return false;
    String url = base + "/" + p;
    WiFiClient plain;
    WiFiClientSecure secure;
    HTTPClient http;
    http.setTimeout(8000);
    bool began;
    if (url.startsWith("https://")) { secure.setInsecure(); began = http.begin(secure, url); }
    else began = http.begin(plain, url);
    if (!began) return false;
    http.addHeader("Authorization", "Bearer " + key);
    if (ranged) http.addHeader("Range", String("bytes=") + from + "-" + to);
    const char *keys[] = {"Content-Range"};
    http.collectHeaders(keys, 1);
    int code = http.GET();
    bool ok = false;
    if (code == 206 || code == 200) {
      if (total) {
        *total = 0;
        String cr = http.header("Content-Range");   // "bytes 0-0/1234"
        int sl = cr.lastIndexOf('/');
        if (sl >= 0) *total = (uint32_t)cr.substring(sl + 1).toInt();
        else if (code == 200) *total = (uint32_t)http.getSize();
      }
      if (out && n) {
        WiFiClient *st = http.getStreamPtr();
        uint32_t skip = code == 200 ? skipOnFull : 0;   // Range を無視された: 先頭から捨てて追いつく
        uint8_t sink[256];
        uint32_t t0 = millis();
        while (skip && millis() - t0 < 15000) {
          int r = st->readBytes(sink, skip < sizeof(sink) ? skip : sizeof(sink));
          if (r <= 0) break;
          skip -= r;
        }
        size_t done = 0;
        if (!skip) {
          const bool yld = yieldTask() && xTaskGetCurrentTaskHandle() == yieldTask();
          while (done < n && millis() - t0 < 15000) {
            const size_t want = yld ? std::min<size_t>(n - done, 4096) : n - done;
            int r = st->readBytes(out + done, want);
            if (r <= 0) break;
            done += r;
            if (yld) vTaskDelay(1);
          }
        }
        ok = !skip && done == n;
      } else ok = true;
    }
    http.end();
    return ok;
  }
  bool size(const char *path, uint32_t &n) override {
    String p = norm(path);
    if (!safe(p)) return false;
    if (szOk && szPath == p) { n = szVal; return true; }
    uint32_t total = 0;
    if (!get(p, true, 0, 0, 0, nullptr, 0, &total) || total == 0) return false;
    szPath = p; szVal = total; szOk = true;
    n = total;
    return true;
  }
  bool read(const char *path, uint32_t off, void *out, size_t n) override {
    String p = norm(path);
    if (!safe(p) || n == 0) return false;
    uint32_t total = 0;
    if (size(path, total) && off + n > total) return false;   // 大きさの照合
    return get(p, true, off, off + n - 1, off, (uint8_t *)out, n, nullptr);
  }
};

// ---- 本体（アプリが渡す表）
struct BuiltinSource : Source {
  const Builtin *tbl = nullptr;
  size_t cnt = 0;
  const Builtin *find(const char *path) const {
    String p = norm(path);
    for (size_t i = 0; i < cnt; i++)
      if (p == norm(tbl[i].path)) return &tbl[i];
    return nullptr;
  }
  bool size(const char *path, uint32_t &n) override {
    const Builtin *b = find(path);
    if (!b) return false;
    n = b->size;
    return true;
  }
  bool read(const char *path, uint32_t off, void *out, size_t n) override {
    const Builtin *b = find(path);
    if (!b || (uint64_t)off + n > b->size) return false;
    memcpy(out, b->data + off, n);
    return true;
  }
};

struct State {
  SdSource sd;
  HttpSource http;
  BuiltinSource builtin;
  Chain chain;
  Env env;
  bool began = false;
};
inline State &st() { static State s; return s; }

inline bool boardHasSd() {
  auto b = M5.getBoard();
  return b == m5::board_t::board_M5StackCoreS3 || b == m5::board_t::board_M5StackCoreS3SE;
}

}  // namespace detail

// setup() で 1 回。id は台帳の名乗り（launcher::begin と同じ）。table は基本の素材（なくてもよい）。
// sdWriteback: CoreS3 でストリーミングで取った素材を SD へ残す（既定は入。次からは SD から読める）
inline void begin(const char *id, const Builtin *table = nullptr, size_t n = 0, bool sdWriteback = true) {
  auto &s = detail::st();
  s.env = env();
  Net net = readNet();
  bool hasSd = s.env.fromLauncher ? s.env.board == "cores3" : detail::boardHasSd();
  bool sdOk = s.env.fromLauncher ? s.env.sd : hasSd;   // 単体: 自分で SD を試す（失敗したら次の道へ落ちる）
  bool netOk = s.env.fromLauncher ? s.env.net : net.ready();
  s.sd.root = String("/apps/") + id + "/data/";
  // 取り寄せ先: ランチャーが同じ id で渡した abase を優先。違う id・空なら自分で組み立てる（url が無ければ空＝ストリーミングは使わない）
  s.http.base = (s.env.fromLauncher && s.env.abase.length() && s.env.id == id) ? s.env.abase
              : (net.url.length() ? assetBase(net.url, id) : String(""));
  s.http.ssid = net.ssid; s.http.pass = net.pass; s.http.ssid2 = net.ssid2; s.http.pass2 = net.pass2; s.http.key = net.key;
  s.builtin.tbl = table; s.builtin.cnt = n;
  s.chain = Chain();
  s.chain.src[(int)Route::Sd] = &s.sd;
  s.chain.src[(int)Route::Http] = &s.http;
  s.chain.src[(int)Route::Builtin] = &s.builtin;
  s.chain.plan = plan(hasSd, sdOk, netOk && net.ready() && s.http.base.length());
  if (sdWriteback && hasSd) s.chain.sink = &s.sd;
  s.began = true;
  Serial.printf("[assets] %s: from=%s sd=%d net=%d routes=%d\n", id, s.env.fromLauncher ? "launcher" : "standalone", sdOk, netOk, s.chain.plan.n);
}

inline bool size(const char *path, uint32_t &n) { auto &s = detail::st(); return s.began && s.chain.size(path, n); }
inline bool read(const char *path, uint32_t off, void *out, size_t n) { auto &s = detail::st(); return s.began && s.chain.read(path, off, out, n); }
// アプリの裏のタスク（loop と別のタスク）から read してよいか。SD の道か、取った物を SD へ書き戻す（sink）ときは false。
// CoreS3 の SD は画面と同じ SPI で、読む前に画面の送りを終える（quiesce → M5.Display.endWrite）。裏のタスクがこれを呼ぶと、
// loop が持っている SPI の錠を別のタスクが返して FreeRTOS の assert で落ちた（2026-12-13 ChaosDiving 0.9.21〜0.9.22）。false のときは loop で読む
inline bool backgroundSafe() {
  auto &s = detail::st();
  if (!s.began || s.chain.sink) return false;
  for (int i = 0; i < s.chain.plan.n; i++) if (s.chain.plan.r[i] == Route::Sd) return false;
  return true;
}
// 最後に成功した道（診断・画面の表示用）。0=SD 1=ストリーミング 2=本体、取れていなければ -1
inline int lastRoute() { auto &s = detail::st(); return s.chain.hasLast ? (int)s.chain.last : -1; }

}  // namespace assets
}  // namespace launcher
