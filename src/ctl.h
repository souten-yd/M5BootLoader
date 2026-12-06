// ControlDeck の機器側 API（/api/v1/companion/device/*）を呼ぶ。Wi-Fi は使うときだけ入れる。
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <vector>
#include "store.h"

#ifndef LAUNCHER_VERSION
#define LAUNCHER_VERSION "0.0.0"
#endif

namespace ctl {

struct App {
  String id, name, version, sha256, url, minLauncher;
  size_t size = 0;
};

bool wifiConnect(const Cfg &c, uint32_t timeoutMs);   // つないで待つ（STA）
void wifiOff();
// 組み付け（6 桁の番号 → 機器の鍵）
bool pair(const Cfg &c, const String &code, String &keyOut, String &error);
// 目録。GET /companion/device/apps → {apps:[{id,name,version,size,sha256,min_launcher,url}]}。失敗は -1
int fetchApps(const Cfg &c, std::vector<App> &out, String &error);
// 時刻と時差（GET /device/status の now・utc_offset_min）
bool fetchTime(const Cfg &c, uint32_t &now, int &tzMin, String &error);
bool postDiag(const Cfg &c, const String &json);
// アプリの bin の住所（目録の url は /api/v1 からの相対・絶対のどちらも受ける）
String binUrl(const Cfg &c, const App &a);
// "0.4.5" 同士の比較（a が新しければ正）
int cmpVer(const String &a, const String &b);
}  // namespace ctl
