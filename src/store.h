// ランチャーの設定と台帳（NVS）。設計: docs/design.md 4・7・8 章
//   cdwifi : ssid / pass            Wi-Fi（ランチャーが持ち主。アプリは読むだけ）。ssid2 / pass2 は予備の接続先（無ければ空＝予備なし。旧版と互換。順序は shim/launcher_wifi.h）
//   cdctl  : url / key / name / tz  ControlDeck の住所・機器の鍵・名前・時差（分）
//   cdlaunch: p<offset 16進> = "id|版"（区画の中身。区画は開始位置で引く: 区画表を書き換えると番号がずれるため）、
//             try / ok = 起動の試行と確認、lastoff = 最後に起動した区画の開始位置、
//             O_<id> = そのアプリの起動する区画の開始位置（UInt）、pend = 区画表を書き換える前に残す「あとで台帳へ載せる」印、
//             res = 再起動をまたいで出す結果、ptv = 区画表の移し替え済みの版（2）、
//             （旧）s0〜s3 = 面の番号の名乗り・last・A_<id>: 旧版のアプリが書く。起動のたびに読み取って上へ移し、消す。stay = アプリから戻ってきた印、req = 更新を頼まれた印、
//             h<offset> = その区画に入れた像の sha256（SD の版との比較用）、u<offset> = その区画を最後に使った順序（LRU・seq の値）、seq = 使った順序の通し番号、
//             auto = 自動起動（1=入）、sn = 最後に時刻を合わせた epoch
//   cdenv  : v / board / launcher / sd / net / id / abase   起動の直前にランチャーが書く「今の環境」（アプリの shim が読む。鍵・パスワードは写さない）。書くのは envstore::publish
//   cdcomp : 0.4.x のコンパニオンの設定。無いときだけ読んで cdwifi / cdctl へ取り込む。ランチャーで変えたら写しも書く
//            （コンパニオンが cdwifi / cdctl を読むようになるまでの移行の間だけ）。
#pragma once
#include <Arduino.h>
#include <Preferences.h>

struct Cfg {
  String ssid, pass;
  String ssid2, pass2;   // 予備の接続先（空なら無し。cdcomp の写しには持たない）
  String url, key;
  String name = "StopWatch";
  int16_t tzMin = 540;
  bool autoStart = true;
  bool wifiSet() const { return ssid.length() > 0; }
  bool ready() const { return ssid.length() && url.length() && key.length(); }
};

namespace store {

inline void load(Cfg &c) {
  Preferences p;
  if (p.begin("cdwifi", true)) {
    c.ssid = p.getString("ssid", "");
    c.pass = p.getString("pass", "");
    c.ssid2 = p.getString("ssid2", "");
    c.pass2 = p.getString("pass2", "");
    p.end();
  }
  if (p.begin("cdctl", true)) {
    c.url = p.getString("url", "");
    c.key = p.getString("key", "");
    c.name = p.getString("name", "StopWatch");
    c.tzMin = p.getShort("tz", 540);
    p.end();
  }
  bool imported = false;
  if (p.begin("cdcomp", true)) {   // 0.4.x の設定（読むだけ）。共通の側が空の項目だけ取り込む
    if (c.ssid.isEmpty()) { c.ssid = p.getString("ssid", ""); c.pass = p.getString("wpass", ""); imported |= c.ssid.length() > 0; }
    if (c.url.isEmpty()) { c.url = p.getString("url", ""); imported |= c.url.length() > 0; }
    if (c.key.isEmpty()) { c.key = p.getString("key", ""); imported |= c.key.length() > 0; }
    if (c.name == "StopWatch") c.name = p.getString("name", "StopWatch");
    p.end();
  }
  if (p.begin("cdlaunch", true)) {
    c.autoStart = p.getUChar("auto", 1) != 0;
    p.end();
  }
  if (imported) {   // 1 回だけ共通の側へ書く（次からは cdwifi / cdctl が先に読まれる）
    if (p.begin("cdwifi", false)) { p.putString("ssid", c.ssid); p.putString("pass", c.pass); p.end(); }
    if (p.begin("cdctl", false)) { p.putString("url", c.url); p.putString("key", c.key); p.putString("name", c.name); p.end(); }
  }
}

inline void save(const Cfg &c) {
  Preferences p;
  if (p.begin("cdwifi", false)) { p.putString("ssid", c.ssid); p.putString("pass", c.pass); p.putString("ssid2", c.ssid2); p.putString("pass2", c.pass2); p.end(); }
  if (p.begin("cdctl", false)) {
    p.putString("url", c.url);
    p.putString("key", c.key);
    p.putString("name", c.name);
    p.putShort("tz", c.tzMin);
    p.end();
  }
  if (p.begin("cdcomp", false)) {   // 移行の間の写し（0.4.x のコンパニオンが読む）
    p.putString("ssid", c.ssid);
    p.putString("wpass", c.pass);
    p.putString("url", c.url);
    p.putString("key", c.key);
    p.putString("name", c.name);
    p.end();
  }
}

inline void saveTz(int16_t tz) {
  Preferences p;
  if (p.begin("cdctl", false)) { p.putShort("tz", tz); p.end(); }
}

inline void setAuto(bool on) {
  Preferences p;
  if (p.begin("cdlaunch", false)) { p.putUChar("auto", on ? 1 : 0); p.end(); }
}

}  // namespace store

// 台帳（cdlaunch）
namespace ledger {

inline String get(const char *k) {
  Preferences p;
  String v;
  if (p.begin("cdlaunch", true)) { v = p.getString(k, ""); p.end(); }
  return v;
}
inline void put(const char *k, const String &v) {
  Preferences p;
  if (p.begin("cdlaunch", false)) { if (v.isEmpty()) p.remove(k); else p.putString(k, v); p.end(); }
}
inline uint32_t getU(const char *k, uint32_t def = 0) {
  Preferences p;
  uint32_t v = def;
  if (p.begin("cdlaunch", true)) { v = p.getUInt(k, def); p.end(); }
  return v;
}
inline void putU(const char *k, uint32_t v) {
  Preferences p;
  if (p.begin("cdlaunch", false)) { p.putUInt(k, v); p.end(); }
}
inline String slotKey(int i) { return String("s") + i; }   // 旧: 面の番号（旧版のアプリの begin() がまだ書く）
inline String actKey(const String &id) { return ("A_" + id).substring(0, 15); }   // 旧: 面の番号
inline String partKey(uint32_t off) { char b[12]; snprintf(b, sizeof(b), "p%x", (unsigned)off); return b; }
inline String shaKey(uint32_t off) { char b[12]; snprintf(b, sizeof(b), "h%x", (unsigned)off); return b; }
inline String useKey(uint32_t off) { char b[12]; snprintf(b, sizeof(b), "u%x", (unsigned)off); return b; }
inline String offKey(const String &id) { return ("O_" + id).substring(0, 15); }
inline bool has(const char *k) {
  Preferences p;
  bool v = false;
  if (p.begin("cdlaunch", true)) { v = p.isKey(k); p.end(); }
  return v;
}
inline void remove(const char *k) {
  Preferences p;
  if (p.begin("cdlaunch", false)) { p.remove(k); p.end(); }
}

// stay / req は読んだら消す（アプリから戻ってきた 1 回だけ有効）
inline bool takeFlag(const char *k) {
  Preferences p;
  bool v = false;
  if (p.begin("cdlaunch", false)) {
    v = p.getUChar(k, 0) != 0;
    if (v) p.remove(k);
    p.end();
  }
  return v;
}

// 起動の試行を記録する。アプリが confirm() で ok に同じ番号を書けば正常。区画は開始位置で持つ
inline void noteBoot(uint32_t off) {
  Preferences p;
  if (p.begin("cdlaunch", false)) {
    p.putUInt("try", p.getUInt("try", 0) + 1);
    p.putUInt("lastoff", off);
    p.end();
  }
}
inline bool lastBootFailed() {
  Preferences p;
  if (!p.begin("cdlaunch", true)) return false;
  uint32_t t = p.getUInt("try", 0), ok = p.getUInt("ok", 0);
  p.end();
  return t != 0 && ok != t;
}
// 使った順序（LRU）: 起動・入れたときに区画へ通し番号を付ける。大きいほど新しい。記録なしは 0
inline void touch(uint32_t off) {
  Preferences p;
  if (p.begin("cdlaunch", false)) {
    uint32_t n = p.getUInt("seq", 0) + 1;
    p.putUInt("seq", n);
    p.putUInt(useKey(off).c_str(), n);
    p.end();
  }
}
constexpr uint32_t kNone = 0xFFFFFFFFu;
inline uint32_t lastOff() { return getU("lastoff", kNone); }

}  // namespace ledger

// 起動するアプリへ渡す環境（cdenv）。アプリの shim（launcher_env.h）が読む。値が変わったときだけ書く（NVS の書き込みを増やさない）。
// 鍵・パスワードは写さない（アプリは cdwifi / cdctl を直に読む）。net は「そろっているか」だけで、つながるかは試さない（起動を遅くしない）。
namespace envstore {

inline String assetBase(const String &url, const String &id) {
  String u = url;
  while (u.endsWith("/")) u.remove(u.length() - 1);
  return u + "/api/v1/companion/device/apps/" + id + "/data";
}

inline void publish(const char *board, const char *launcher, bool sd, bool net, const String &id, const String &url) {
  String abase = (net && id.length()) ? assetBase(url, id) : String("");   // 名乗りの無いアプリ（id 空）には取り寄せ先を渡さない
  Preferences p;
  if (!p.begin("cdenv", false)) return;
  if (p.getUChar("v", 0) != 1) p.putUChar("v", 1);
  if (p.getString("board", "") != board) p.putString("board", board);
  if (p.getString("launcher", "") != launcher) p.putString("launcher", launcher);
  if (p.getUChar("sd", 255) != (sd ? 1 : 0)) p.putUChar("sd", sd ? 1 : 0);
  if (p.getUChar("net", 255) != (net ? 1 : 0)) p.putUChar("net", net ? 1 : 0);
  if (p.getString("id", "") != id) p.putString("id", id);
  if (p.getString("abase", "") != abase) p.putString("abase", abase);
  p.end();
}

}  // namespace envstore
