#include "ctl.h"
#include "sdcat.h"
#include "boardq.h"
#include "osplan.h"
#include "strings.h"
#include "../shim/launcher_wifi.h"
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#ifndef LAUNCHER_NO_TLS
#include <WiFiClientSecure.h>
#endif

namespace ctl {
namespace {
WiFiClient plain;
#ifndef LAUNCHER_NO_TLS
WiFiClientSecure secure;
#endif

bool beginHttp(HTTPClient &http, const String &url) {
#ifndef LAUNCHER_NO_TLS
  if (url.startsWith("https://")) {
    secure.setInsecure();   // LAN 内の自己署名を想定（コンパニオンと同じ。固定は未対応・第 2 段の署名で補う）
    return http.begin(secure, url);
  }
#else
  if (url.startsWith("https://")) return false;   // TLS なしのビルド（http の LAN のみ）
#endif
  return http.begin(plain, url);
}
String api(const Cfg &c, const String &path) { return c.url + "/api/v1/companion/device" + path; }
// 自分の機種を付ける（ControlDeck は機種の bin があるアプリだけを返す。board を知らない古い ControlDeck は無視する）
String withBoard(const String &url) { return String(boardq::withBoard(url.c_str(), boardq::kBoard).c_str()); }
void authorize(HTTPClient &http, const Cfg &c) {
  http.addHeader("Authorization", "Bearer " + c.key);
  http.addHeader("User-Agent", String("ControlDeckLauncher/") + LAUNCHER_VERSION);
  http.addHeader("X-Firmware", String("launcher-") + LAUNCHER_VERSION);
}
String detailOf(const String &body, int code) {
  JsonDocument doc;
  if (!deserializeJson(doc, body) && doc["detail"].is<const char *>()) return String((const char *)doc["detail"]);
  if (code <= 0) return String("通信できません（") + HTTPClient::errorToString(code) + "）";
  return String("エラー ") + code;
}
}  // namespace

namespace {
// 前につながった接続先（NVS cdwfast: ssid・ch・bssid。shim/launcher_assets.h の HttpSource::online() と同じ記録）。パスワードは書かない
bool fastRecord(const String &ssid, uint8_t &ch, uint8_t bssid[6]) {
  Preferences fp;
  String fs;
  ch = 0;
  if (fp.begin("cdwfast", true)) {
    fs = fp.getString("ssid", "");
    ch = fp.getUChar("ch", 0);
    if (fp.getBytes("bssid", bssid, 6) != 6) ch = 0;
    fp.end();
  }
  return ch && fs.length() && fs == ssid;
}
void fastClear() { Preferences fp; if (fp.begin("cdwfast", false)) { fp.clear(); fp.end(); } }
// つながった接続先がプライマリなら覚える（同じ値なら書かない。NVS の書き込みを増やさない）
void fastSave(const Cfg &c) {
  if (WiFi.SSID() != c.ssid) return;
  const uint8_t *b = WiFi.BSSID();
  uint8_t ch = (uint8_t)WiFi.channel();
  if (!b) return;
  uint8_t oldB[6] = {};
  uint8_t oldCh = 0;
  if (fastRecord(c.ssid, oldCh, oldB) && oldCh == ch && !memcmp(oldB, b, 6)) return;
  Preferences fp;
  if (fp.begin("cdwfast", false)) { fp.putString("ssid", WiFi.SSID()); fp.putUChar("ch", ch); fp.putBytes("bssid", b, 6); fp.end(); }
}
}  // namespace

bool wifiConnect(const Cfg &c, uint32_t timeoutMs) {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);   // 大きな受信を安定させる。使い終わったら wifiOff
  // 近道: 前につながったプライマリのチャンネルと BSSID へ直接つなぐ（全チャンネルのスキャンを飛ばす。StopWatch で 7.2 秒 → 1 秒ほど）。
  // 4 秒でつながらなければ記録を消して、下のふつうの探し方へ（親機のチャンネルが変わったなど）。予備（ssid2）の記録では近道しない
  {
    uint8_t fch = 0, fb[6] = {};
    if (fastRecord(c.ssid, fch, fb)) {
      WiFi.setScanMethod(WIFI_FAST_SCAN);
      WiFi.begin(c.ssid.c_str(), c.pass.c_str(), fch, fb);
      uint32_t t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < 4000) delay(20);
      if (WiFi.status() == WL_CONNECTED) { Serial.printf("wifi: fast %lums\n", (unsigned long)(millis() - t0)); return true; }
      Serial.println("wifi: fast failed");
      fastClear();
      WiFi.disconnect(false, false);
      delay(100);
    }
  }
  // 同じ名前の AP が複数あるとき（初期名の SSID・中継器・メッシュ）、既定の速いスキャンは最初に見つけた AP につなぎ、
  // 弱い方を選ぶと鍵の交換が時間切れ（reason 15）になる（2026-12-06 StopWatch）。全チャンネルを調べて最も強い AP へ。
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  // 予備（ssid2）があるときだけスキャンして順を決める（shim/launcher_wifi.h。アプリの shim と同じ規則）。1 回ごとに timeoutMs
  bool hasS = c.ssid2.length() > 0, pVis = false, sVis = false;
  if (hasS) {
    int n = WiFi.scanNetworks(false, false);
    for (int i = 0; i < n; i++) { String s = WiFi.SSID(i); if (s == c.ssid) pVis = true; if (s == c.ssid2) sVis = true; }
    WiFi.scanDelete();
  }
  int used = launcher::wifi::connectInOrder(launcher::wifi::order(hasS, pVis, sVis), [&](int w) {
    if (WiFi.status() != WL_CONNECTED && w == launcher::wifi::Secondary) { WiFi.disconnect(false, false); delay(100); }   // 失敗したプライマリの再試行を止めてから
    if (w == launcher::wifi::Secondary) WiFi.begin(c.ssid2.c_str(), c.pass2.c_str()); else WiFi.begin(c.ssid.c_str(), c.pass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) delay(50);
    return WiFi.status() == WL_CONNECTED;
  });
  if (used >= 0) Serial.printf("wifi: %s\n", used == launcher::wifi::Secondary ? "secondary" : "primary");   // SSID・パスワードは出さない
  if (used >= 0) fastSave(c);   // 次の近道のために覚える（プライマリのときだけ）
  return used >= 0;
}

void wifiOff() {
  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_OFF);
}

int fetchApps(const Cfg &c, std::vector<App> &out, String &error, CatalogInfo *info) {
  out.clear();
  if (info) *info = CatalogInfo();
  HTTPClient http;
#if defined(M5OS)
  // M5OS は ELF だけを使う。kind=m5os で ELF の版・大きさ・sha を正本にした目録を取る（旧い問い合わせでは、
  // 旧ランチャーの bin と同じ版の ELF しか付かず、bin の無い・版の違うアプリは その場で起動 できなかった）
  const String appsUrl = withBoard(api(c, "/apps")) + "&kind=m5os";
#else
  const String appsUrl = withBoard(api(c, "/apps"));
#endif
  if (!beginHttp(http, appsUrl)) {
    error = "アドレスが正しくありません";
    return -1;
  }
  http.setTimeout(10000);
  authorize(http, c);
  int code = http.GET();
  String resp = code > 0 ? http.getString() : String();
  http.end();
  if (code != 200) {
    error = detailOf(resp, code);
    return -1;
  }
  JsonDocument doc;
  if (deserializeJson(doc, resp) || !doc["apps"].is<JsonArray>()) {
    error = "アプリ一覧を読み取れません";
    return -1;
  }
  if (info) {
    info->updating = doc["updating"] | false;
    info->retryAfter = doc["retry_after"] | 0;
    info->updateId = String((const char *)(doc["update"]["id"] | ""));
    info->updateVersion = String((const char *)(doc["update"]["version"] | ""));
  }
  for (JsonObject o : doc["apps"].as<JsonArray>()) {
    if (!boardq::forBoard(o["board"] | "", boardq::kBoard)) continue;   // 別の機種の版は入れない（board なしは StopWatch 用）
    App a;
    a.id = String((const char *)(o["id"] | ""));
    a.name = String((const char *)(o["name"] | ""));
    a.version = String((const char *)(o["version"] | ""));
    a.sha256 = String((const char *)(o["sha256"] | ""));
    a.url = String((const char *)(o["url"] | ""));
    a.minLauncher = String((const char *)(o["min_launcher"] | ""));
    a.elfUrl = String((const char *)(o["elf"]["url"] | ""));
    a.elfSha256 = String((const char *)(o["elf"]["sha256"] | ""));
    a.elfSha256.toLowerCase();
    a.elfSize = o["elf"]["size"] | 0;
    a.size = o["size"] | 0;
#if defined(M5OS)
    a.stack = o["stack"] | 0;
    if (o["save"].is<JsonObject>()) serializeJson(o["save"], a.saveJson);
    a.netKeep = o["net_keep"].is<bool>() ? (o["net_keep"].as<bool>() ? 1 : 0) : -1;
    // ELF の sha256 は必須（16 進 64 桁）・大きさも 0 を通さない。欠けた物は入れない（2026-12-19）
    if (a.elfUrl.length() && (!osplan::validSha256(a.elfSha256.c_str()) || a.elfSize == 0)) a.elfBad = true;
#endif
    { std::vector<uint16_t> ic = sdcat::decodeIcon(o["icon"] | ""); a.icon.assign(ic.begin(), ic.end()); }   // 任意。形が違えば空（色と頭文字のアイコンになる）
    a.color = o["color"] | "";
    if (a.id.isEmpty() || a.version.isEmpty() || a.sha256.length() != 64 || a.size == 0) continue;   // 欠けた項目は入れない
    if (a.name.isEmpty()) a.name = a.id;
    out.push_back(a);
    if (out.size() >= kMaxCatalog) break;
  }
  return (int)out.size();
}

bool fetchTime(const Cfg &c, uint32_t &now, int &tzMin, String &error) {
  HTTPClient http;
  if (!beginHttp(http, api(c, "/status"))) {
    error = "アドレスが正しくありません";
    return false;
  }
  http.setTimeout(10000);
  authorize(http, c);
  int code = http.GET();
  String resp = code > 0 ? http.getString() : String();
  http.end();
  if (code != 200) {
    error = detailOf(resp, code);
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, resp)) {
    error = "応答を読めません";
    return false;
  }
  now = doc["now"] | 0;
  tzMin = doc["utc_offset_min"] | 540;
  return true;
}

bool postDiag(const Cfg &c, const String &json) {
  HTTPClient http;
  if (!beginHttp(http, api(c, "/diag"))) return false;
  http.setTimeout(10000);
  http.addHeader("Content-Type", "application/json");
  authorize(http, c);
  int code = http.POST(json);
  http.end();
  return code == 202;
}

namespace {
// 目録の url を絶対の住所にする（無ければ fallback の口）
String resolveUrl(const Cfg &c, const String &u, const String &fallbackPath) {
  if (u.startsWith("http://") || u.startsWith("https://")) return withBoard(u);
  if (u.startsWith("/api/")) return withBoard(c.url + u);
  if (u.startsWith("/companion/")) return withBoard(c.url + "/api/v1" + u);
  if (u.startsWith("/")) return withBoard(c.url + u);
  return withBoard(api(c, fallbackPath));
}
}  // namespace

String binUrl(const Cfg &c, const App &a) { return resolveUrl(c, a.url, "/apps/" + a.id + "/bin"); }
String elfUrl(const Cfg &c, const App &a) {
  if (a.elfUrl.startsWith("http://") || a.elfUrl.startsWith("https://")) return a.elfUrl;   // GitHub の Release などはそのまま
  return resolveUrl(c, a.elfUrl, "/apps/" + a.id + "/elf");
}
String launcherBinUrl(const Cfg &c, const LauncherOffer &o) { return resolveUrl(c, o.url, "/launcher/firmware"); }

int fetchLauncher(const Cfg &c, LauncherOffer &out, String &error) {
  out = LauncherOffer();
  HTTPClient http;
#if defined(M5OS)
  const String lurl = withBoard(api(c, "/launcher")) + "&kind=m5os";   // M5OS の像（ランチャーの像とは別。届いた像の印でも確かめる）
#else
  const String lurl = withBoard(api(c, "/launcher"));
#endif
  if (!beginHttp(http, lurl)) {
    error = "アドレスが正しくありません";
    return -1;
  }
  http.setTimeout(10000);
  authorize(http, c);
  int code = http.GET();
  String resp = code > 0 ? http.getString() : String();
  http.end();
  if (code == 404) return 0;   // 配信なし（古い ControlDeck も 404）
  if (code != 200) {
    error = detailOf(resp, code);
    return -1;
  }
  JsonDocument doc;
  if (deserializeJson(doc, resp)) {
    error = "応答を読めません";
    return -1;
  }
  out.version = String((const char *)(doc["version"] | ""));
  out.sha256 = String((const char *)(doc["sha256"] | ""));
  out.url = String((const char *)(doc["url"] | ""));
  out.board = String((const char *)(doc["board"] | ""));
  out.size = doc["size"] | 0;
  out.sha256.toLowerCase();
  if (out.version.isEmpty() || out.sha256.length() != 64 || out.size == 0) {
    error = "配信の項目が欠けています";
    return -1;
  }
  return 1;
}

namespace {
// HTTPClient::writeToStream へ渡す受け皿。受け取った分を sink へ流す（チャンク転送も HTTPClient が解く）
class SinkStream : public Stream {
 public:
  SinkStream(Sink s, void *u) : sink_(s), user_(u) {}
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t *d, size_t n) override {
    if (stopped) return 0;
    // 全体の締め切りとやめる操作（urlGet のみ）。操作の確認は 100ms に 1 回（タッチの読みを毎チャンクでしない）
    if (deadline && (int32_t)(millis() - deadline) > 0) { stopped = true; timedOut = true; return 0; }
    if (cancel && millis() - lastPoll >= 100) {
      lastPoll = millis();
      if (cancel()) { stopped = true; cancelled = true; return 0; }
    }
    if (!sink_(d, n, user_)) { stopped = true; return 0; }
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  bool stopped = false, timedOut = false, cancelled = false;
  uint32_t deadline = 0;           // millis() の締め切り（0 = 無し）
  bool (*cancel)() = nullptr;      // true でやめる
  uint32_t lastPoll = 0;
 private:
  Sink sink_;
  void *user_;
};
}  // namespace

GetResult dataGet(const Cfg &c, const String &apiPath, const String &ifNoneMatch, Sink sink, void *user, uint32_t timeoutMs) {
  GetResult r;
  HTTPClient http;
  if (!beginHttp(http, api(c, String("/apps/") + apiPath))) { r.err = "アドレスが正しくありません"; return r; }
  http.setTimeout(timeoutMs);
  http.setReuse(false);
  authorize(http, c);
  if (ifNoneMatch.length()) http.addHeader("If-None-Match", ifNoneMatch);
  const char *hdrs[] = {"Retry-After"};
  http.collectHeaders(hdrs, 1);
  int code = http.GET();
  r.code = code;
  if (code == 429) {
    r.retryAfter = http.header("Retry-After").toInt();
    http.end();
    return r;
  }
  if (code != 200) {
    r.err = code > 0 ? String("エラー ") + code : String("通信できません（") + HTTPClient::errorToString(code) + "）";
    http.end();
    return r;
  }
  SinkStream ss(sink, user);
  int n = http.writeToStream(&ss);
  r.stopped = ss.stopped;
  r.complete = n >= 0 && !ss.stopped;
  if (n < 0 && !ss.stopped) r.err = String("受信が途中で切れました（") + n + "）";
  http.end();
  return r;
}

GetResult urlGet(const Cfg &c, const String &url, Sink sink, void *user, uint32_t timeoutMs, uint32_t totalMs, bool (*cancel)()) {
  GetResult r;
  const uint32_t t0 = millis();   // 締め切りは接続から数える
  HTTPClient http;
  if (!beginHttp(http, url)) { r.err = "アドレスが正しくありません"; return r; }
  http.setTimeout(timeoutMs);
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);   // GitHub の Release は別の住所へ転送する
  if (c.url.length() && url.startsWith(c.url)) authorize(http, c);   // 鍵は ControlDeck へだけ送る
  else http.addHeader("User-Agent", String("ControlDeckLauncher/") + LAUNCHER_VERSION);
  int code = http.GET();
  r.code = code;
  if (code != 200) {
    r.err = code > 0 ? String("エラー ") + code : String("通信できません（") + HTTPClient::errorToString(code) + "）";
    http.end();
    return r;
  }
  SinkStream ss(sink, user);
  if (totalMs) { ss.deadline = t0 + totalMs; if (!ss.deadline) ss.deadline = 1; }
  ss.cancel = cancel;
  int n = http.writeToStream(&ss);
  r.stopped = ss.stopped;
  r.timedOut = ss.timedOut;
  r.cancelled = ss.cancelled;
  r.complete = n >= 0 && !ss.stopped;
  if (ss.timedOut) r.err = tx::kErrDlTimeout;
  else if (ss.cancelled) r.err = tx::kErrCancelled;
  else if (n < 0 && !ss.stopped) r.err = String("受信が途中で切れました（") + n + "）";
  http.end();
  return r;
}
#if defined(M5OS)
int saveList(const Cfg &c, std::vector<SaveInfo> &out, String &error) {
  out.clear();
  HTTPClient http;
  if (!beginHttp(http, api(c, "/saves"))) { error = "アドレスが正しくありません"; return -1; }
  http.setTimeout(10000);
  authorize(http, c);
  int code = http.GET();
  String resp = code > 0 ? http.getString() : String();
  http.end();
  if (code == 404) return -2;
  if (code != 200) { error = detailOf(resp, code); return -1; }
  JsonDocument doc;
  if (deserializeJson(doc, resp) || !doc["saves"].is<JsonArray>()) { error = "セーブの一覧を読み取れません"; return -1; }
  for (JsonObject o : doc["saves"].as<JsonArray>()) {
    SaveInfo s;
    s.app = String((const char *)(o["app"] | ""));
    s.sha256 = String((const char *)(o["sha256"] | ""));
    s.sha256.toLowerCase();
    s.rev = o["rev"] | 0;
    s.size = o["size"] | 0;
    if (s.app.isEmpty()) continue;
    out.push_back(s);
    if (out.size() >= 64) break;
  }
  return (int)out.size();
}

namespace {
struct BufSink {
  uint8_t *buf;
  size_t cap, n;
  bool over;
};
bool bufSink(const uint8_t *d, size_t n, void *u) {
  BufSink *b = (BufSink *)u;
  if (b->n + n > b->cap) { b->over = true; return false; }
  memcpy(b->buf + b->n, d, n);
  b->n += n;
  return true;
}
}  // namespace

SaveGetRes saveGet(const Cfg &c, const String &app, uint8_t *buf, size_t cap) {
  SaveGetRes r;
  HTTPClient http;
  if (!beginHttp(http, api(c, "/saves/" + app + "/data"))) { r.err = "アドレスが正しくありません"; return r; }
  http.setTimeout(15000);
  http.setReuse(false);
  authorize(http, c);
  const char *hdrs[] = {"X-Save-Rev", "X-Sha256"};
  http.collectHeaders(hdrs, 2);
  int code = http.GET();
  r.code = code;
  if (code != 200) {
    r.err = code > 0 ? String("エラー ") + code : String("通信できません（") + HTTPClient::errorToString(code) + "）";
    http.end();
    return r;
  }
  r.rev = (uint32_t)http.header("X-Save-Rev").toInt();
  r.sha256 = http.header("X-Sha256");
  r.sha256.toLowerCase();
  BufSink bs{buf, cap, 0, false};
  SinkStream ss(bufSink, &bs);
  int n = http.writeToStream(&ss);
  http.end();
  r.n = bs.n;
  if (bs.over) { r.err = "束が大きすぎます"; r.code = -1; }
  else if (n < 0) { r.err = String("受信が途中で切れました（") + n + "）"; r.code = -1; }
  return r;
}

SavePutRes savePut(const Cfg &c, const String &app, const uint8_t *buf, size_t n, uint32_t baseRev, bool force, const String &sha256) {
  SavePutRes r;
  HTTPClient http;
  String path = "/saves/" + app + (force ? String("?force=1") : String("?base_rev=") + baseRev);
  if (!beginHttp(http, api(c, path))) { r.err = "アドレスが正しくありません"; return r; }
  http.setTimeout(15000);
  http.setReuse(false);
  authorize(http, c);
  http.addHeader("Content-Type", "application/octet-stream");
  http.addHeader("X-Sha256", sha256);
  int code = http.sendRequest("PUT", (uint8_t *)buf, n);
  String resp = code > 0 ? http.getString() : String();
  http.end();
  r.code = code;
  if (code == 200 || code == 201 || code == 409) {
    JsonDocument doc;
    if (!deserializeJson(doc, resp)) {
      r.rev = doc["rev"] | 0;
      r.sha256 = String((const char *)(doc["sha256"] | ""));
      r.sha256.toLowerCase();
    }
    if (code == 201) r.code = 200;
    return r;
  }
  r.err = detailOf(resp, code);
  return r;
}
#endif

int cmpVer(const String &a, const String &b) {
  int i = 0, j = 0;
  for (int k = 0; k < 4; k++) {
    int x = 0, y = 0;
    while (i < (int)a.length() && isDigit(a[i])) x = x * 10 + (a[i++] - '0');
    while (j < (int)b.length() && isDigit(b[j])) y = y * 10 + (b[j++] - '0');
    if (x != y) return x > y ? 1 : -1;
    if (i < (int)a.length() && a[i] == '.') i++;
    if (j < (int)b.length() && b[j] == '.') j++;
  }
  return 0;
}
}  // namespace ctl
