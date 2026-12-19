// ControlDeck の機器側 API（/api/v1/companion/device/*）を呼ぶ。Wi-Fi は使うときだけ入れる。
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <string>
#include <vector>
#include "store.h"

#ifndef LAUNCHER_VERSION
#define LAUNCHER_VERSION "0.0.0"
#endif

namespace ctl {

// アイコン（32×32 の RGB565 = 2KB）の置き場。目録の件数が増えても内蔵 RAM を使わない（malloc は 4KB 未満を内蔵 RAM に取る。件数 × 2KB を PSRAM へ）。取れなければ通常の malloc
template <class T>
struct PsAlloc {
  using value_type = T;
  PsAlloc() = default;
  template <class U> PsAlloc(const PsAlloc<U> &) {}
  T *allocate(size_t n) {
    void *p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = malloc(n * sizeof(T));
    if (!p) abort();
    return (T *)p;
  }
  void deallocate(T *p, size_t) { free(p); }   // heap_caps_malloc の領域も free で返せる
  template <class U> bool operator==(const PsAlloc<U> &) const { return true; }
  template <class U> bool operator!=(const PsAlloc<U> &) const { return false; }
};

// 目録の 1 件の最大数（ControlDeck の GET /device/apps は件数の指定が無く全件を返す。機器側で打ち切る）
constexpr size_t kMaxCatalog = 32;

struct App {
  String id, name, version, sha256, url, minLauncher;
  size_t size = 0;
  std::vector<uint16_t, PsAlloc<uint16_t>> icon;   // 目録の "icon"（任意）。32×32 の RGB565（リトルエンディアン）を base64 にしたもの。SD の app.json と同じ形
  std::string color;            // 目録の "color"（任意）。"#RRGGBB"
  // M5OS の ELF（任意。docs/os.md）: "elf":{"url","sha256","size"}。url は絶対（GitHub の Release など）か /api/v1 からの相対
  String elfUrl, elfSha256;
  size_t elfSize = 0;
  bool elfBad = false;   // elf の項目があるのに sha256（16 進 64 桁）か大きさが無い・不正。入れない・起動しない
  uint32_t stack = 0;    // 目録の "stack"（任意・バイト）。app.json の stack と同じ。0 = OS の loop のタスク
  String saveJson;       // 目録の "save"（任意）。app.json と同じ形 {"sync":bool,"exclude":[…]} を文字列のまま。空なら置き場の今の値を残す
  int netKeep = -1;      // 目録の "net_keep"（任意）: 1=起動後も Wi-Fi をつないだまま渡す・0=切って渡す・-1=印なし（設定の既定に従う）
};

bool wifiConnect(const Cfg &c, uint32_t timeoutMs);   // つないで待つ（STA）
void wifiOff();
// 目録。GET /companion/device/apps?board=<機種> → {apps:[{id,name,board,version,size,sha256,min_launcher,url,icon?,color?}]}。失敗は -1
// 自分の機種と違う項目（board なしは StopWatch 用）は捨てる
// info を渡すと、目録の更新中の印も受け取る（ControlDeck が GitHub から取り込み中: updating・retry_after・update。古い ControlDeck は返さない＝updating なし）
struct CatalogInfo {
  bool updating = false;
  int retryAfter = 0;      // 秒。無ければ 0
  String updateId, updateVersion;   // 取り込み中のアプリ（任意）
};
int fetchApps(const Cfg &c, std::vector<App> &out, String &error, CatalogInfo *info = nullptr);
// 時刻と時差（GET /device/status の now・utc_offset_min）
bool fetchTime(const Cfg &c, uint32_t &now, int &tzMin, String &error);
bool postDiag(const Cfg &c, const String &json);
// アプリの bin の住所（目録の url は /api/v1 からの相対・絶対のどちらも受ける）。?board=<機種> を付ける
String binUrl(const Cfg &c, const App &a);
// M5OS の ELF の住所（絶対ならそのまま。相対は /api/v1 から）
String elfUrl(const Cfg &c, const App &a);
// ランチャー自身の配信（自己更新・design.md 19 章）。GET /companion/device/launcher?board=<機種>
//   → {"version","size","sha256","url","board"?}。無ければ 404（返り値 0）。ある 1・失敗 -1
struct LauncherOffer {
  String version, sha256, url, board;
  size_t size = 0;
};
int fetchLauncher(const Cfg &c, LauncherOffer &out, String &error);
// 配信の url（/api/v1 からの相対・絶対のどちらも受ける）。?board=<機種> を付ける
String launcherBinUrl(const Cfg &c, const LauncherOffer &o);
// 素材の取り寄せ（SD の差分更新・design.md 20 章）。GET /companion/device/apps/<id>/<path>。path は URL エンコード済み（"data-index" か "data/<相対パス>"）。
// 届いた分を sink(buf, n, user) へ渡す。sink が false を返したら受信をやめる（stopped）。ifNoneMatch が空でなければ If-None-Match を付ける。
using Sink = bool (*)(const uint8_t *, size_t, void *);
struct GetResult {
  int code = -1;            // HTTP の状態（通信できなければ -1）
  int retryAfter = 0;       // 429 の Retry-After（秒）
  bool stopped = false;     // sink が止めた
  bool complete = false;    // 最後まで受け取った（200 のとき）
  bool timedOut = false;    // 全体の締め切り（urlGet の totalMs）に達した
  bool cancelled = false;   // やめる操作（urlGet の cancel）で止めた
  String err;
};
GetResult dataGet(const Cfg &c, const String &apiPath, const String &ifNoneMatch, Sink sink, void *user, uint32_t timeoutMs = 15000);
// 絶対の住所から取る（転送に従う）。鍵は住所が ControlDeck のときだけ付ける（GitHub などへは送らない）
// totalMs: 全体の締め切り（0 = 無し。ELF の取得は osplan::deadlineMs(size)）。cancel: 100ms ごとに呼び、true でやめる（画面のある経路のボタン・タッチ）。
// 無通信の待ちは timeoutMs（1 回の読み）で切れる。締め切りとやめる操作は届いたチャンクの間で効く
GetResult urlGet(const Cfg &c, const String &url, Sink sink, void *user, uint32_t timeoutMs = 15000, uint32_t totalMs = 0, bool (*cancel)() = nullptr);
#if defined(M5OS)
// セーブの同期（docs/savesync.md 3 章）。口は /companion/device/saves。束は本文（application/octet-stream・64KB まで）
struct SaveInfo {
  String app, sha256;   // sha256 は 64 字
  uint32_t rev = 0;
  uint32_t size = 0;
};
// 持ち主のセーブの一覧。返り値は件数、失敗は -1（error に理由）。ControlDeck が古くて口が無いとき（404）は -2
int saveList(const Cfg &c, std::vector<SaveInfo> &out, String &error);
struct SaveGetRes {
  int code = -1;       // HTTP の状態（通信できなければ -1）。404 は ControlDeck にセーブが無い
  uint32_t rev = 0;    // X-Save-Rev
  String sha256;       // X-Sha256
  size_t n = 0;        // 受け取った大きさ
  String err;
};
// 最新の束を buf（cap バイト）へ取る。cap を超えれば失敗（err）。buf は呼び出し側（PSRAM）
SaveGetRes saveGet(const Cfg &c, const String &app, uint8_t *buf, size_t cap);
struct SavePutRes {
  int code = -1;       // 200・409（rev・sha256 は今の最新）・通信できなければ -1
  uint32_t rev = 0;
  String sha256;
  String err;
};
// 束を送る。force なら base_rev を問わず最新にする。sha256 は束の 64 字
SavePutRes savePut(const Cfg &c, const String &app, const uint8_t *buf, size_t n, uint32_t baseRev, bool force, const String &sha256);
#endif
// "0.4.5" 同士の比較（a が新しければ正）
int cmpVer(const String &a, const String &b);
}  // namespace ctl
