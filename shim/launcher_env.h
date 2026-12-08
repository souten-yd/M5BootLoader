// ランチャーが起動の直前に NVS（cdenv）へ書く「今の環境」を読む。アプリは何も設定しない。
// cdenv が無い（古いランチャー・USB で単体に書いたアプリ）ときは fromLauncher=false を返し、
// 呼び出し側は自分で SD を試し、cdwifi / cdctl から net を判断する形に落ちる。
// cdenv の項目: v（形式の版 1）・board（"stopwatch" / "cores3"）・launcher（ランチャーの版）・sd（0/1）・net（0/1）・id・abase。
// 鍵・パスワードは cdenv に無い。Wi-Fi・url・key は cdwifi / cdctl を読むだけ（書かない・ログに出さない）。
#pragma once
#include <Arduino.h>
#include <Preferences.h>

namespace launcher {

struct Env {
  bool fromLauncher = false;   // cdenv があったか
  uint8_t v = 0;
  String board, launcher, id, abase;
  bool sd = false, net = false;
};

inline Env env() {
  Env e;
  Preferences p;
  if (!p.begin("cdenv", true)) return e;   // 名前空間が無いと false
  e.v = p.getUChar("v", 0);
  if (e.v == 0) { p.end(); return e; }
  e.fromLauncher = true;
  e.board = p.getString("board", "");
  e.launcher = p.getString("launcher", "");
  e.id = p.getString("id", "");
  e.abase = p.getString("abase", "");
  e.sd = p.getUChar("sd", 0) != 0;
  e.net = p.getUChar("net", 0) != 0;
  p.end();
  return e;
}

// ランチャーの設定の読み取り（読むだけ）
struct Net {
  String ssid, pass, ssid2, pass2, url, key;   // ssid2/pass2 = 予備の接続先（無ければ空）
  bool ready() const { return ssid.length() && url.length() && key.length(); }
};

inline Net readNet() {
  Net n;
  Preferences p;
  if (p.begin("cdwifi", true)) { n.ssid = p.getString("ssid", ""); n.pass = p.getString("pass", ""); n.ssid2 = p.getString("ssid2", ""); n.pass2 = p.getString("pass2", ""); p.end(); }
  if (p.begin("cdctl", true)) { n.url = p.getString("url", ""); n.key = p.getString("key", ""); p.end(); }
  return n;
}

inline String assetBase(const String &url, const String &id) {
  String u = url;
  while (u.endsWith("/")) u.remove(u.length() - 1);
  return u + "/api/v1/companion/device/apps/" + id + "/data";
}

}  // namespace launcher
