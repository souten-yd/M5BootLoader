// セーブの同期の実行（M5OS。docs/savesync.md）。純粋な判断は savesync.h。ここは NVS の読み書き・SD・ControlDeck との通信・裏のタスク・USB の命令。
//   NVS の名前空間（アプリの id）→ 束 CDSV（exclude を除く・鍵の順）→ sha256 → 判断の表 → PUT／GET して書き戻し／記録だけ。
//   作業用の束（64KB）は PSRAM（内蔵 RAM を増やさない。docs/os.md 3 章）。タスクは同期の間だけ作り、終われば消える。
#pragma once
#if defined(M5OS)
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/sha256.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <algorithm>
#include <string>
#include <vector>
#include "../os/appstore.h"
#include "ctl.h"
#include "savesync.h"
#include "sdlock.h"
#include "store.h"

namespace savesyncrun {

constexpr size_t kBuf = savesync::kMaxBundle + 16;   // 文字列の終わりの 0 の分の余り

// 裏のタスクの状態。アプリの起動はこれを見て最大 3 秒待つ（書き戻しの途中では打ち切らない）
inline volatile bool g_running = false;
inline volatile bool g_writing = false;

// ---------------------------------------------------------------- 名前空間（NVS）
inline bool validNs(const std::string &id) {
  if (id.empty() || id.size() > savesync::kMaxKey) return false;   // NVS の名前空間は 15 字まで
  for (char c : id)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}

struct Key {
  char k[16];
  uint8_t type;   // savesync::Type。0 = 束にできない型（触らない）
};

inline uint8_t fromNvs(nvs_type_t t) {
  switch (t) {
    case NVS_TYPE_U8: return savesync::U8;
    case NVS_TYPE_I8: return savesync::I8;
    case NVS_TYPE_U16: return savesync::U16;
    case NVS_TYPE_I16: return savesync::I16;
    case NVS_TYPE_U32: return savesync::U32;
    case NVS_TYPE_I32: return savesync::I32;
    case NVS_TYPE_U64: return savesync::U64;
    case NVS_TYPE_I64: return savesync::I64;
    case NVS_TYPE_STR: return savesync::Str;
    case NVS_TYPE_BLOB: return savesync::Blob;
    default: return 0;
  }
}

inline bool excluded(const std::vector<std::string> &ex, const char *k) {
  for (auto &e : ex)
    if (e == k) return true;
  return false;
}

// 名前空間の全部の鍵（鍵の順）。exclude は含めない
inline void listKeys(const char *ns, const std::vector<std::string> &ex, std::vector<Key> &out) {
  out.clear();
  nvs_iterator_t it = nullptr;
  for (esp_err_t e = nvs_entry_find("nvs", ns, NVS_TYPE_ANY, &it); e == ESP_OK; e = nvs_entry_next(&it)) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    if (excluded(ex, info.key)) continue;
    Key k;
    strncpy(k.k, info.key, 15);
    k.k[15] = 0;
    k.type = fromNvs(info.type);
    out.push_back(k);
  }
  nvs_release_iterator(it);
  std::sort(out.begin(), out.end(), [](const Key &a, const Key &b) { return strcmp(a.k, b.k) < 0; });
}

// 今の名前空間を束にする（buf は kBuf バイト）。成功で nullptr、失敗は理由。len = 束の大きさ・keys = 入れた鍵の数
inline const char *buildBundle(const char *ns, const std::vector<std::string> &ex, uint8_t *buf, size_t &len, int &keys) {
  std::vector<Key> ks;
  listKeys(ns, ex, ks);
  savesync::Builder b(buf, savesync::kMaxBundle);
  keys = 0;
  nvs_handle_t h = 0;
  bool opened = false;
  if (!ks.empty()) {
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return "NVS を開けません";
    opened = true;
  }
  const char *err = nullptr;
  for (auto &k : ks) {
    if (!k.type) continue;
    uint8_t *p = nullptr;
    esp_err_t r = ESP_OK;
    uint8_t tmp[8];
    switch (k.type) {
      case savesync::U8: case savesync::I8: case savesync::U16: case savesync::I16:
      case savesync::U32: case savesync::I32: case savesync::U64: case savesync::I64: {
        uint32_t w = (uint32_t)savesync::typeWidth(k.type);
        p = b.add(k.type, k.k, w);
        if (!p) { err = "束が大きすぎます"; break; }
        // 範囲外の書き込みを避けるため、型ごとの取り出しは tmp 経由（p は 4 バイト境界とは限らない）
        switch (k.type) {
          case savesync::U8: r = nvs_get_u8(h, k.k, (uint8_t *)tmp); break;
          case savesync::I8: r = nvs_get_i8(h, k.k, (int8_t *)tmp); break;
          case savesync::U16: { uint16_t v; r = nvs_get_u16(h, k.k, &v); memcpy(tmp, &v, 2); break; }
          case savesync::I16: { int16_t v; r = nvs_get_i16(h, k.k, &v); memcpy(tmp, &v, 2); break; }
          case savesync::U32: { uint32_t v; r = nvs_get_u32(h, k.k, &v); memcpy(tmp, &v, 4); break; }
          case savesync::I32: { int32_t v; r = nvs_get_i32(h, k.k, &v); memcpy(tmp, &v, 4); break; }
          case savesync::U64: { uint64_t v; r = nvs_get_u64(h, k.k, &v); memcpy(tmp, &v, 8); break; }
          default: { int64_t v; r = nvs_get_i64(h, k.k, &v); memcpy(tmp, &v, 8); break; }
        }
        if (r == ESP_OK) memcpy(p, tmp, w);
        break;
      }
      case savesync::Str: {
        size_t l = 0;
        r = nvs_get_str(h, k.k, nullptr, &l);
        if (r != ESP_OK || l < 1) { err = "NVS を読めません"; break; }
        p = b.add(savesync::Str, k.k, (uint32_t)(l - 1));
        if (!p) { err = "束が大きすぎます"; break; }
        r = nvs_get_str(h, k.k, (char *)p, &l);   // 終わりの 0 が 1 バイトはみ出る（kBuf の余りで受ける。次の項目が上書きする）
        break;
      }
      default: {
        size_t l = 0;
        r = nvs_get_blob(h, k.k, nullptr, &l);
        if (r != ESP_OK) { err = "NVS を読めません"; break; }
        p = b.add(savesync::Blob, k.k, (uint32_t)l);
        if (!p) { err = "束が大きすぎます"; break; }
        if (l) r = nvs_get_blob(h, k.k, p, &l);
        break;
      }
    }
    if (err) break;
    if (r != ESP_OK) { err = "NVS を読めません"; break; }
    keys++;
  }
  if (opened) nvs_close(h);
  if (err) return err;
  len = b.finish();
  return len ? nullptr : "束を作れません";
}

// 束を名前空間へ書き戻す。先に全部を検査し、書いてから束に無い鍵（exclude 以外）を消す（途中で失敗しても元の鍵を先に消さない）。成功で nullptr
inline const char *restoreBundle(const char *ns, const std::vector<std::string> &ex, const uint8_t *buf, size_t len) {
  if (!savesync::validate(buf, len)) return "束が壊れています";
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return "NVS を開けません";
  const char *err = nullptr;
  std::vector<std::string> have;
  savesync::Reader rd(buf, len);
  savesync::Item it;
  while (rd.next(it)) {
    if (excluded(ex, it.key)) continue;
    have.push_back(it.key);
    esp_err_t r = ESP_OK;
    switch (it.type) {
      case savesync::U8: r = nvs_set_u8(h, it.key, it.val[0]); break;
      case savesync::I8: r = nvs_set_i8(h, it.key, (int8_t)it.val[0]); break;
      case savesync::U16: { uint16_t v; memcpy(&v, it.val, 2); r = nvs_set_u16(h, it.key, v); break; }
      case savesync::I16: { int16_t v; memcpy(&v, it.val, 2); r = nvs_set_i16(h, it.key, v); break; }
      case savesync::U32: { uint32_t v; memcpy(&v, it.val, 4); r = nvs_set_u32(h, it.key, v); break; }
      case savesync::I32: { int32_t v; memcpy(&v, it.val, 4); r = nvs_set_i32(h, it.key, v); break; }
      case savesync::U64: { uint64_t v; memcpy(&v, it.val, 8); r = nvs_set_u64(h, it.key, v); break; }
      case savesync::I64: { int64_t v; memcpy(&v, it.val, 8); r = nvs_set_i64(h, it.key, v); break; }
      case savesync::Str: { std::string s((const char *)it.val, it.vlen); r = nvs_set_str(h, it.key, s.c_str()); break; }
      default: r = nvs_set_blob(h, it.key, it.val, it.vlen); break;
    }
    if (r != ESP_OK) { err = "NVS へ書けません（空きが足りない？）"; break; }
  }
  if (!err) {   // 束に無い鍵を消す（束にできない型の鍵は触らない）
    std::sort(have.begin(), have.end());
    std::vector<Key> ks;
    listKeys(ns, ex, ks);
    for (auto &k : ks)
      if (k.type && !std::binary_search(have.begin(), have.end(), std::string(k.k))) nvs_erase_key(h, k.k);
  }
  if (!err && nvs_commit(h) != ESP_OK) err = "NVS を確定できません";
  nvs_close(h);
  return err;
}

// ---------------------------------------------------------------- sha256・前回の記録（ossave）
inline std::string shaHex(const uint8_t *b, size_t n) {
  uint8_t d[32];
  mbedtls_sha256(b, n, d, 0);
  static const char *h = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < 32; i++) { s += h[d[i] >> 4]; s += h[d[i] & 15]; }
  return s;
}
inline savesync::Prev loadPrev(const std::string &id) {
  Preferences p;
  if (!p.begin("ossave", true)) return savesync::Prev();
  String v = p.getString(id.c_str(), "");
  p.end();
  return savesync::parsePrev(v.c_str());
}
inline void storePrev(const std::string &id, uint32_t rev, const std::string &sha16) {
  Preferences p;
  if (!p.begin("ossave", false)) return;
  String v = savesync::formatPrev(rev, sha16).c_str();
  if (p.getString(id.c_str(), "") != v) p.putString(id.c_str(), v);   // 同じなら書かない（NVS を減らさない）
  p.end();
}

// ---------------------------------------------------------------- 同期するアプリ
struct Target {
  std::string id;
  std::vector<std::string> ex;
};
// app.json に save.sync が true のアプリ（本体・SD の両方）。id が NVS の名前空間にできないものは除く
inline void targets(std::vector<Target> &out, bool onlySync = true) {
  out.clear();
  std::vector<appstore::App> v;
  bool sdOk;
  appstore::scanAll(v, sdOk, false);
  for (auto &a : v) {
    if (onlySync && !a.saveSync) continue;
    if (!validNs(a.id)) { if (a.saveSync) Serial.printf("[save] skip %s (id が 15 字を超える・使えない文字)\n", a.id.c_str()); continue; }
    Target *t = nullptr;
    for (auto &x : out) if (x.id == a.id) t = &x;
    if (!t) { out.emplace_back(); t = &out.back(); t->id = a.id; }
    for (auto &e : a.saveExclude)
      if (std::find(t->ex.begin(), t->ex.end(), e) == t->ex.end()) t->ex.push_back(e);
  }
}
inline const Target *findTarget(const std::vector<Target> &ts, const std::string &id) {
  for (auto &t : ts) if (t.id == id) return &t;
  return nullptr;
}

// ---------------------------------------------------------------- 控えのファイル（CoreS3: SD の /saves/<id>.cdsv と .prev。StopWatch は export のときだけ本体）
inline appstore::Where storeWhere() {
#if defined(BOARD_CORES3)
  return appstore::Where::Sd;
#else
  return appstore::Where::Flash;
#endif
}
inline std::string cdsvPath(const std::string &id, const char *suffix = ".cdsv") { return "/saves/" + id + suffix; }

// 控えを書く。今の .cdsv と同じなら何も書かない。違えば .cdsv を .prev へ回して新しい束を置く。scratch は kBuf バイト。成功で nullptr
inline const char *writeCopy(const std::string &id, const uint8_t *buf, size_t len, uint8_t *scratch) {
  appstore::Where w = storeWhere();
  if (!appstore::usable(w)) return "置き場を開けません";
  fs::FS &fs = *appstore::fsOf(w);
  sdlock::Guard guard(10000);   // 裏のタスク: 10 秒待っても取れなければ失敗にして、次の同期へ回す
  if (!guard.ok()) return "SD が使用中です";
  if (!fs.exists("/saves")) fs.mkdir("/saves");
  std::string path = cdsvPath(id), prev = cdsvPath(id, ".prev"), part = cdsvPath(id, ".part");
  if (fs.exists(path.c_str())) {
    File f = fs.open(path.c_str());
    if (f && !f.isDirectory() && f.size() == len && len <= savesync::kMaxBundle) {
      size_t n = f.read(scratch, len);
      f.close();
      if (n == len && !memcmp(scratch, buf, len)) return nullptr;
    } else if (f) {
      f.close();
    }
  }
  File o = fs.open(part.c_str(), FILE_WRITE);
  if (!o) return "控えを書けません";
  bool ok = o.write(buf, len) == len;
  o.close();
  if (!ok) { fs.remove(part.c_str()); return "控えを書けません"; }
  fs.remove(prev.c_str());
  if (fs.exists(path.c_str())) fs.rename(path.c_str(), prev.c_str());
  if (!fs.rename(part.c_str(), path.c_str())) return "控えの改名に失敗しました";
  return nullptr;
}
inline const char *readCopy(const std::string &id, const char *suffix, uint8_t *buf, size_t &len) {
  appstore::Where w = storeWhere();
  if (!appstore::usable(w)) return "置き場を開けません";
  fs::FS &fs = *appstore::fsOf(w);
  sdlock::Guard guard(10000);
  if (!guard.ok()) return "SD が使用中です";
  File f = fs.open(cdsvPath(id, suffix).c_str());
  if (!f || f.isDirectory()) return "ファイルがありません";
  size_t n = f.size();
  if (n < savesync::kHeader || n > savesync::kMaxBundle) { f.close(); return "大きさが不正です"; }
  len = f.read(buf, n);
  f.close();
  return len == n ? nullptr : "読み込みに失敗しました";
}

inline uint8_t *alloc() { return (uint8_t *)heap_caps_malloc(kBuf, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

// ---------------------------------------------------------------- 同期の本体
inline const char *actName(savesync::Act a) {
  switch (a) {
    case savesync::Act::None: return "none";
    case savesync::Act::Put: return "put";
    case savesync::Act::PutForce: return "put-force";
    case savesync::Act::Get: return "get";
    default: return "adopt";
  }
}

// 全部を同期する。返り値は失敗したアプリの数。秘密（Wi-Fi・鍵）は出さない
inline int runSync(const Cfg &cfg) {
  std::vector<Target> ts;
  targets(ts);
  if (ts.empty()) return 0;
  uint8_t *A = alloc(), *B = alloc();   // A = 手元の束・B = ControlDeck の束（読み戻しの作業にも使う）
  if (!A || !B) { if (A) heap_caps_free(A); if (B) heap_caps_free(B); Serial.println("[save] メモリが足りません"); return (int)ts.size(); }
  int fail = 0;
  bool net = cfg.ready(), mine = false, haveRemote = false;
  std::vector<ctl::SaveInfo> remote;
  if (net) {
    if (WiFi.status() != WL_CONNECTED) {
      mine = ctl::wifiConnect(cfg, 12000);
      if (!mine) { ctl::wifiOff(); net = false; }
    }
  }
  if (net) {
    String e;
    int r = ctl::saveList(cfg, remote, e);
    haveRemote = r >= 0;
    if (r < 0) Serial.printf("[save] 一覧を取れません（%s）\n", r == -2 ? "ControlDeck に口がありません" : e.c_str());
  }
  for (auto &t : ts) {
    size_t len = 0;
    int keys = 0;
    const char *err = buildBundle(t.id.c_str(), t.ex, A, len, keys);
    if (err) { Serial.printf("[save] %s: %s\n", t.id.c_str(), err); fail++; continue; }
    std::string sha = shaHex(A, len), s16 = sha.substr(0, 16);
    savesync::Prev prev = loadPrev(t.id);
    savesync::Remote rem;
    if (haveRemote)
      for (auto &s : remote)
        if (s.app == t.id.c_str()) { rem.exists = true; rem.rev = s.rev; rem.sha = savesync::sha16Of(s.sha256.c_str()); }
    String why;
    if (!haveRemote) {
      Serial.printf("[save] %s: keys=%d sha=%s（ControlDeck に届かない・控えだけ）\n", t.id.c_str(), keys, s16.c_str());
    } else {
      savesync::Decision d = savesync::decide(s16, keys, prev, rem);
      Serial.printf("[save] %s: keys=%d sha=%s prev=%s remote=%s act=%s%s\n", t.id.c_str(), keys, s16.c_str(),
                    prev.has ? savesync::formatPrev(prev.rev, prev.sha).c_str() : "-",
                    rem.exists ? savesync::formatPrev(rem.rev, rem.sha).c_str() : "-", actName(d.act), d.conflict ? " conflict" : "");
      if (d.conflict) ledger::put("ossy", String("conflict ") + t.id.c_str() + " local=" + s16.c_str() + " remote=" + rem.sha.c_str());
      bool force = d.act == savesync::Act::PutForce;
      if (d.act == savesync::Act::Put || force) {
        ctl::SavePutRes pr = ctl::savePut(cfg, t.id.c_str(), A, len, prev.has ? prev.rev : 0, force, sha.c_str());
        if (pr.code == 409 && !force) {   // 食い違い（こちらが知らない間に ControlDeck が進んだ）: 手元を最新にする。前の版は履歴に残る
          ledger::put("ossy", String("conflict(409) ") + t.id.c_str());
          pr = ctl::savePut(cfg, t.id.c_str(), A, len, 0, true, sha.c_str());
        }
        if (pr.code == 200 && pr.rev) storePrev(t.id, pr.rev, s16);
        else { Serial.printf("[save] %s: PUT 失敗（%d %s）\n", t.id.c_str(), pr.code, pr.err.c_str()); fail++; continue; }
      } else if (d.act == savesync::Act::Adopt) {
        storePrev(t.id, rem.rev, s16);
      } else if (d.act == savesync::Act::Get) {
        ctl::SaveGetRes gr = ctl::saveGet(cfg, t.id.c_str(), B, savesync::kMaxBundle);
        const char *ge = nullptr;
        if (gr.code != 200) ge = gr.err.length() ? gr.err.c_str() : "GET 失敗";
        else if (!savesync::validate(B, gr.n)) ge = "届いた束が壊れています";
        else if (gr.sha256.length() == 64 && shaHex(B, gr.n) != gr.sha256.c_str()) ge = "届いた束の sha256 が合いません";
        if (!ge) {
          g_writing = true;
          ge = restoreBundle(t.id.c_str(), t.ex, B, gr.n);
          if (ge) {   // 書き戻しに失敗: 元の中身へ戻す（半端な状態を次の同期で ControlDeck へ送らない）
            const char *rb = restoreBundle(t.id.c_str(), t.ex, A, len);
            Serial.printf("[save] %s: 書き戻し失敗（%s）元へ戻す: %s\n", t.id.c_str(), ge, rb ? rb : "ok");
          }
          g_writing = false;
        }
        if (ge) {
          ledger::put("ossy", String("get failed ") + t.id.c_str() + ": " + ge);
          Serial.printf("[save] %s: GET 失敗（%s）\n", t.id.c_str(), ge);
          fail++;
          continue;
        }
        // 書いた後の手元の sha を前回の記録にする（exclude の違いがあっても次の判断が「変わっていない」になる）
        keys = 0;
        if (buildBundle(t.id.c_str(), t.ex, A, len, keys)) { fail++; continue; }
        s16 = shaHex(A, len).substr(0, 16);
        storePrev(t.id, gr.rev ? gr.rev : rem.rev, s16);
        ledger::put("ossy", String("restored ") + t.id.c_str() + " rev=" + (gr.rev ? gr.rev : rem.rev));
      }
    }
#if defined(BOARD_CORES3)
    if (keys > 0) {   // CoreS3 は SD の控え（StopWatch は本体の FAT へ置かない。export のときだけ）
      const char *ce = writeCopy(t.id, A, len, B);
      if (ce) Serial.printf("[save] %s: 控え: %s\n", t.id.c_str(), ce);
    }
#endif
  }
  heap_caps_free(A);
  heap_caps_free(B);
  if (mine) ctl::wifiOff();
  if (fail) ledger::put("ossy", String("fail=") + fail);
  return fail;
}

// ---------------------------------------------------------------- 裏のタスク
inline void taskMain(void *p) {
  Cfg *c = (Cfg *)p;
  runSync(*c);
  delete c;
  g_running = false;
  vTaskDelete(nullptr);   // スタックはアイドルのタスクが返す
}
// OS のホームが出た後に呼ぶ。同期するアプリが無ければ何もしない（Wi-Fi も入れない）
inline void start(const Cfg &c) {
  if (g_running) return;
  g_running = true;
  Cfg *cp = new Cfg(c);
  if (xTaskCreate(taskMain, "savesync", 12288, cp, 1, nullptr) != pdPASS) {
    delete cp;
    g_running = false;
  }
}
// 終わるのを最大 ms 待つ。書き戻しの途中ならそれが終わるまで（最大 +10 秒）待つ。終わっていれば true
inline bool waitIdle(uint32_t ms) {
  uint32_t t = millis();
  while (g_running && millis() - t < ms) delay(20);
  while (g_writing && millis() - t < ms + 10000) delay(20);
  return !g_running;
}

// ---------------------------------------------------------------- USB の命令（save list|sync|export <id>|import <id> [prev]）
// 返り値: 命令として扱ったら true
inline bool handleSerial(const String &line, const Cfg &cfg) {
  if (line != "save" && !line.startsWith("save ")) return false;
  String a = line.length() > 5 ? line.substring(5) : String("");
  a.trim();
  if (a == "list") {
    std::vector<Target> ts;
    targets(ts, false);
    uint8_t *A = alloc();
    if (!A) { Serial.println("ERR memory"); return true; }
    waitIdle(10000);
    std::vector<Target> sy;
    targets(sy);
    for (auto &t : ts) {
      appstore::Where w = storeWhere();
      bool sync = findTarget(sy, t.id) != nullptr;
      size_t len = 0;
      int keys = 0;
      const char *e = buildBundle(t.id.c_str(), t.ex, A, len, keys);
      savesync::Prev p = loadPrev(t.id);
      bool copy = false;
      if (appstore::usable(w)) { sdlock::Guard g; copy = appstore::fsOf(w)->exists(cdsvPath(t.id).c_str()); }
      Serial.printf("save %s sync=%d keys=%d bytes=%u sha=%s prev=%s copy=%d%s%s\n", t.id.c_str(), sync, keys, (unsigned)len,
                    e ? "-" : shaHex(A, len).substr(0, 16).c_str(), p.has ? savesync::formatPrev(p.rev, p.sha).c_str() : "-", copy, e ? " err=" : "", e ? e : "");
    }
    heap_caps_free(A);
    Serial.printf("END last=%s\n", ledger::get("ossy").c_str());
    return true;
  }
  if (a == "sync") {
    if (!cfg.ready()) { Serial.println("ERR not paired"); return true; }
    waitIdle(30000);
    Serial.println("RUNNING");
    int f = runSync(cfg);
    Serial.println(f ? "ERR failed" : "OK");
    return true;
  }
  bool isExp = a.startsWith("export "), isImp = a.startsWith("import ");
  if (isExp || isImp) {
    String rest = a.substring(7);
    rest.trim();
    String sub = "";
    int sp = rest.indexOf(' ');
    if (sp > 0) { sub = rest.substring(sp + 1); sub.trim(); rest = rest.substring(0, sp); }
    std::string id = rest.c_str();
    if (!validNs(id)) { Serial.println("ERR id"); return true; }
    std::vector<Target> ts;
    targets(ts, false);
    const Target *t = findTarget(ts, id);
    std::vector<std::string> ex = t ? t->ex : std::vector<std::string>();
    waitIdle(30000);
    uint8_t *A = alloc(), *B = alloc();
    if (!A || !B) { if (A) heap_caps_free(A); if (B) heap_caps_free(B); Serial.println("ERR memory"); return true; }
    size_t len = 0;
    int keys = 0;
    const char *e = buildBundle(id.c_str(), ex, A, len, keys);
    if (isExp) {   // 手元の束をファイル（/saves/<id>.cdsv）へ。PC へは sdctl の get で取る
      if (!e && !keys) e = "セーブがありません";
      if (!e) e = writeCopy(id, A, len, B);
      if (e) Serial.printf("ERR %s\n", e);
      else Serial.printf("OK /saves/%s.cdsv bytes=%u keys=%d sha256=%s\n", id.c_str(), (unsigned)len, keys, shaHex(A, len).c_str());
    } else {   // /saves/<id>.cdsv（sub=prev なら .prev）を読んで書き戻す。前回の記録は変えない（次の同期で ControlDeck へ送られる）
      size_t n = 0;
      const char *re = readCopy(id, sub == "prev" ? ".prev" : ".cdsv", B, n);
      if (!re && !savesync::validate(B, n)) re = "束が壊れています";
      if (!re && e) re = e;   // 元へ戻せない（今の束を作れない）なら書かない
      if (!re) {
        g_writing = true;
        re = restoreBundle(id.c_str(), ex, B, n);
        if (re) restoreBundle(id.c_str(), ex, A, len);
        g_writing = false;
      }
      if (re) Serial.printf("ERR %s\n", re);
      else { uint16_t c = 0; savesync::validate(B, n, &c); Serial.printf("OK imported keys=%u\n", (unsigned)c); }
    }
    heap_caps_free(A);
    heap_caps_free(B);
    return true;
  }
  Serial.println("ERR usage: save list | save sync | save export <id> | save import <id> [prev]");
  return true;
}

}  // namespace savesyncrun
#endif
