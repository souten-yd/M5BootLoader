// M5OS のアプリの置き場（docs/os.md）。アプリは「ELF ＋ 名乗り」のファイルの組で、置き場は 2 つ:
//   SD   : /apps/<id>/app.elf と app.json（CoreS3 の主の置き場。PC からは tools/sdctl.py push-app で置く）
//   本体 : FAT の区画 ffat の /apps/<id>/app.elf と app.json（StopWatch の置き場・CoreS3 は SD が無いとき）
// app.json は今のランチャーの SD の形と同じ（{"name","version","sha256",…}。sdcat.h）。sha256 は app.elf のもの。
// 素材（/apps/<id>/data/）はアプリが自分で読む（shim の launcher_assets.h）。この部品は触らない。
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FFat.h>
#include <FS.h>
#include <mbedtls/sha256.h>
#include <vector>
#include "../src/ffatopen.h"
#include "../src/osplan.h"
#include "../src/sdcat.h"
#include "../src/strings.h"
#include "../src/sdlock.h"
#if defined(BOARD_CORES3)
#include "../src/sdstore.h"
#endif

namespace appstore {

enum class Where : uint8_t { Flash = 0, Sd = 1 };

struct App : sdcat::App {
  Where where = Where::Flash;
  bool saveSync = false;                   // app.json の "save":{"sync":true,"exclude":[…]}（docs/savesync.md）。true のアプリだけ ControlDeck と同期する
  std::vector<std::string> saveExclude;    // 機器ごとに違ってよい鍵（音量・向きなど）。束に入れず、書き戻しでも触らない
  uint32_t stack = 0;   // app.json の "stack"（バイト）。0 なら OS の loop のタスク（16KB）でそのまま動かす（docs/os.md 3 章）
};

constexpr uint32_t kMinElf = 1024;
constexpr uint32_t kMaxElf = 6 * 1024 * 1024;   // PSRAM へ全部読むので、PSRAM の空きより十分小さく

inline std::string elfPath(const std::string &id) { return "/apps/" + id + "/app.elf"; }
inline std::string jsonPath(const std::string &id) { return sdcat::jsonPath(id); }

inline bool g_flash = false;
// 本体の置き場（ffat）を開く。作り直す（format）のは、区画が空（先頭が全部 0xFF）で、作り直してよい経路のときだけ（src/ffatopen.h）。
// 空の区画の作り直しは OS の最初の起動で 10 秒ほどかかる。起動の経路（osRunEarly）は ffatopen::g_allowFormat=false にして作り直さない
inline bool flashBegin() {
  if (g_flash) return true;
  g_flash = ffatopen::mount();
  if (g_flash && !FFat.exists("/apps")) FFat.mkdir("/apps");
  return g_flash;
}

inline bool sdBegin() {
#if defined(BOARD_CORES3)
  return sdstore::begin();
#else
  return false;
#endif
}

inline fs::FS *fsOf(Where w) {
#if defined(BOARD_CORES3)
  if (w == Where::Sd) return &SD;
#endif
  return w == Where::Flash ? (fs::FS *)&FFat : nullptr;
}

inline bool usable(Where w) { return w == Where::Sd ? sdBegin() : flashBegin(); }

// 1 つの置き場を読んで out へ足す。読めなければ false（SD が無いなど）
// 1 つのアプリの app.json と app.elf を読む（ロックと開くのは呼ぶ側）
inline bool readOne(fs::FS &fs, Where w, const std::string &id, App &a, bool icon = true) {
  if (!sdcat::validId(id)) return false;
  File j = fs.open(jsonPath(id).c_str());
  File b = fs.open(elfPath(id).c_str());
  if (!j || !b || b.isDirectory()) { if (j) j.close(); if (b) b.close(); return false; }
  JsonDocument doc;
  bool okJson = !deserializeJson(doc, j);
  uint32_t sz = (uint32_t)b.size();
  j.close();
  b.close();
  if (!okJson || sz < kMinElf || sz > kMaxElf) return false;
  a.where = w;
  a.id = id;
  a.name = doc["name"] | "";
  a.version = doc["version"] | "";
  bool vs = true;
  a.sha256 = sdcat::normSha(doc["sha256"] | "", vs);
  a.size = sz;
  a.description = doc["description"] | "";
  if (icon) a.icon = sdcat::decodeIcon(doc["icon"] | "");
  a.color = doc["color"] | "";
  a.stack = doc["stack"] | 0;
  a.saveSync = doc["save"]["sync"] | false;
  a.saveExclude.clear();
  if (doc["save"]["exclude"].is<JsonArray>())
    for (JsonVariant e : doc["save"]["exclude"].as<JsonArray>())
      if (e.is<const char *>() && a.saveExclude.size() < 32) a.saveExclude.push_back(e.as<const char *>());
  if (a.name.empty()) a.name = id;
  return !a.version.empty() && vs;
}

// 起動のときに 1 つだけ読む（/apps の全部を読まない。CoreS3 の SD で 166ms → 数十 ms）
inline bool findOne(Where w, const std::string &id, App &a) {
  if (!usable(w)) return false;
  sdlock::Guard guard;
  return readOne(*fsOf(w), w, id, a, false);
}

inline bool scanOne(Where w, std::vector<App> &out, bool icon = true) {
  if (!usable(w)) return false;
  fs::FS &fs = *fsOf(w);
  sdlock::Guard guard;
  File root = fs.open("/apps");
  if (!root || !root.isDirectory()) return true;
  for (File d = root.openNextFile(); d; d = root.openNextFile()) {
    if (!d.isDirectory()) { d.close(); continue; }
    std::string id = d.name();
    size_t sl = id.rfind('/');
    if (sl != std::string::npos) id = id.substr(sl + 1);
    d.close();
    App a;
    if (readOne(fs, w, id, a, icon)) out.push_back(a);
  }
  root.close();
  return true;
}

// 両方の置き場（SD が先）。同じ id が両方にあれば両方を返す（どちらを起動するかは呼び出し側が版で決める）
inline void scanAll(std::vector<App> &out, bool &sdOk, bool icon = true) {
  out.clear();
  sdOk = false;
#if defined(BOARD_CORES3)
  sdOk = scanOne(Where::Sd, out, icon);
#endif
  scanOne(Where::Flash, out, icon);
}

inline String hex(const uint8_t d[32]) {
  static const char *h = "0123456789abcdef";
  String s;
  s.reserve(64);
  for (int i = 0; i < 32; i++) { s += h[d[i] >> 4]; s += h[d[i] & 15]; }
  return s;
}

// app.elf を PSRAM（4 バイト境界）へ全部読む。sha256 を照合する。成功で空の文字列（buf は heap_caps_free で返す）
inline String load(const App &a, uint8_t *&buf, size_t &len) {
  buf = nullptr;
  len = 0;
  // sha256 の無い app.json は実行しない（途中で切れた・書き換わった像を照合できない）。2026-12-19
  if (!osplan::validSha256(a.sha256.c_str())) return tx::kErrNoSha;
  if (!usable(a.where)) return a.where == Where::Sd ? "SD カードを読めません" : "本体の置き場を開けません";
  fs::FS &fs = *fsOf(a.where);
  sdlock::Guard guard;
  File f = fs.open(elfPath(a.id).c_str());
  if (!f) return "app.elf がありません";
  size_t n = f.size();
  if (n < kMinElf || n > kMaxElf) { f.close(); return "app.elf の大きさが不正です"; }
  buf = (uint8_t *)heap_caps_aligned_alloc(4, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) { f.close(); return "メモリが足りません"; }
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  size_t done = 0;
  String err;
  // 内蔵 RAM の受け皿へ読んでから PSRAM へ写す（SD・FAT の DMA は PSRAM へ直接書けず、512 バイトずつの写しになって遅い）
  constexpr size_t kChunk = 16384;
  uint8_t *bounce = (uint8_t *)heap_caps_malloc(kChunk, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  uint32_t tRead = 0, tSha = 0;
  while (done < n) {
    size_t want = min(bounce ? kChunk : (size_t)32768, n - done);
    uint32_t t = micros();
    int r = f.read(bounce ? bounce : buf + done, want);
    if (r > 0 && bounce) memcpy(buf + done, bounce, r);
    tRead += micros() - t;
    if (r <= 0) { err = "読み込みに失敗しました"; break; }
    t = micros();
    mbedtls_sha256_update(&sha, buf + done, r);
    tSha += micros() - t;
    done += r;
  }
  if (bounce) heap_caps_free(bounce);
  Serial.printf("[os] load: read=%ums sha=%ums bounce=%d\n", (unsigned)(tRead / 1000), (unsigned)(tSha / 1000), bounce != nullptr);
  uint8_t d[32];
  mbedtls_sha256_finish(&sha, d);
  mbedtls_sha256_free(&sha);
  f.close();
  if (err.isEmpty() && hex(d) != a.sha256.c_str()) err = "sha256 が app.json と一致しません";
  if (!err.isEmpty()) { heap_caps_free(buf); buf = nullptr; return err; }
  len = n;
  return "";
}

// 置き場へ書く（目録・PC から）。一時名（.part）へ書き、sha256 を照合してから改名する。途中で失敗したら元のファイルは変わらない
// app.json の中身を作る: 今の app.json（あれば）の項目を全部引き継ぎ、渡された項目だけを上書きする（2026-12-19）。
// 目録から入れ直す・その場で起動の写しで作り直すと、save の同期の設定・stack・icon が消え、セーブの同期が止まり、32KB 要るアプリが 16KB で動いていた。
// stack が 0・saveJson が空なら今の値のまま（目録が配らない項目を消さない）
inline String mergeJson(Where w, const std::string &id, const char *name, const char *version, const char *sha, const char *color,
                        uint32_t stack, const char *saveJson) {
  JsonDocument j;
  if (usable(w)) {
    sdlock::Guard guard;
    File old = fsOf(w)->open(jsonPath(id).c_str());
    if (old) {
      if (deserializeJson(j, old) || !j.is<JsonObject>()) j.clear();
      old.close();
    }
  }
  if (!j.is<JsonObject>()) j.to<JsonObject>();
  if (name && *name) j["name"] = name;
  j["version"] = version;
  j["sha256"] = sha;
  if (color && *color) j["color"] = color;
  if (stack) j["stack"] = stack;
  if (saveJson && *saveJson) {
    JsonDocument sv;
    if (!deserializeJson(sv, saveJson) && sv.is<JsonObject>()) j["save"] = sv;
  }
  String out;
  serializeJson(j, out);
  return out;
}

struct Writer {
  Where where = Where::Flash;
  std::string id;
  File f;
  mbedtls_sha256_context sha;
  size_t got = 0, want = 0;
  bool open = false;

  String begin(Where w, const std::string &appId, size_t size) {
    where = w; id = appId; got = 0; want = size;
    if (!sdcat::validId(id)) return "id が不正です";
    if (size == 0 || size > kMaxElf) return tx::kErrBadSize;   // 大きさ 0 は通さない（目録の elf.size は必須）
    if (!usable(w)) return "置き場を開けません";
    fs::FS &fs = *fsOf(w);
    sdlock::Guard guard;
    if (!fs.exists("/apps")) fs.mkdir("/apps");
    std::string dir = "/apps/" + id;
    if (!fs.exists(dir.c_str())) fs.mkdir(dir.c_str());
    f = fs.open((elfPath(id) + ".part").c_str(), FILE_WRITE);
    if (!f) return "書き込めません";
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    open = true;
    return "";
  }
  bool write(const uint8_t *p, size_t n) {
    if (!open) return false;
    sdlock::Guard guard;
    if (f.write(p, n) != n) return false;
    mbedtls_sha256_update(&sha, p, n);
    got += n;
    return true;
  }
  // jsonText: 置く app.json の中身（name・version・sha256…）。expectSha（64 桁の 16 進）で必ず照合する
  String finish(const String &expectSha, const String &jsonText) {
    if (!open) return "開いていません";
    uint8_t d[32];
    mbedtls_sha256_finish(&sha, d);
    mbedtls_sha256_free(&sha);
    open = false;
    fs::FS &fs = *fsOf(where);
    sdlock::Guard guard;
    f.close();
    std::string part = elfPath(id) + ".part";
    if (got != want) { fs.remove(part.c_str()); return "大きさが違います"; }
    if (!osplan::validSha256(expectSha.c_str())) { fs.remove(part.c_str()); return tx::kErrElfInfo; }   // 空の sha256 は照合なしで通さない
    if (hex(d) != osplan::lowerSha(expectSha.c_str()).c_str()) { fs.remove(part.c_str()); return "sha256 が一致しません"; }
    File j = fs.open((jsonPath(id) + ".part").c_str(), FILE_WRITE);
    if (!j || j.print(jsonText) != jsonText.length()) { if (j) j.close(); fs.remove(part.c_str()); return "app.json を書けません"; }
    j.close();
    fs.remove(elfPath(id).c_str());
    if (!fs.rename(part.c_str(), elfPath(id).c_str())) return "改名に失敗しました";
    fs.remove(jsonPath(id).c_str());
    if (!fs.rename((jsonPath(id) + ".part").c_str(), jsonPath(id).c_str())) return "app.json の改名に失敗しました";
    return "";
  }
  void abort() {
    if (!open) return;
    mbedtls_sha256_free(&sha);
    open = false;
    sdlock::Guard guard;
    f.close();
    fsOf(where)->remove((elfPath(id) + ".part").c_str());
  }
};

// アプリ（ELF と名乗り）を消す。素材（data/）は残す（消すのは呼び出し側が決める）
inline bool remove(const App &a) {
  if (!usable(a.where)) return false;
  fs::FS &fs = *fsOf(a.where);
  sdlock::Guard guard;
  bool ok = fs.remove(elfPath(a.id).c_str());
  fs.remove(jsonPath(a.id).c_str());
  return ok;
}

inline uint64_t freeBytes(Where w) {
  if (!usable(w)) return 0;
#if defined(BOARD_CORES3)
  if (w == Where::Sd) return SD.totalBytes() - SD.usedBytes();
#endif
  return FFat.freeBytes();
}

}  // namespace appstore
