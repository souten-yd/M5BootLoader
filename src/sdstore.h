// マイクロ SD の保管庫（CoreS3）。置き方と決まりは sdcat.h。
// SD の SPI（SCK36・MISO35・MOSI37・CS4）は画面と同じバス（CoreS3 の画面は DC が GPIO35＝SD の MISO と同じ）。
// そのため「SD を使う間は画面を触らない」: 読む区間は 1 つの SD セッション（begin → 読む → end）に閉じ、
// 終わったら SPI を解放して画面の SPI を初期化し直す（reclaimDisplay）。フラッシュへ写す段は SD を使わないので、画面に進み具合を出せる。
// 像は PSRAM へ全部読み込み、sha256 を数える。宣言された sha256 と違えば、フラッシュに触る前に失敗できる（今の区画を壊さない）。
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>
#include <M5Unified.h>
#include <SD.h>
#include <SPI.h>
#include <mbedtls/sha256.h>
#include <vector>
#include "installer.h"
#include "sdcat.h"
#include "sdlock.h"

namespace sdstore {

constexpr int kSck = 36, kMiso = 35, kMosi = 37, kCs = 4;
constexpr uint32_t kHz = 20000000;
constexpr uint32_t kHzFast = 40000000;   // M5OS がアプリを読むとき（画面の初期化の前）だけ。開けなければ 20MHz に戻す
inline bool g_fast = false;
inline bool g_open = false;

// SD の SPI は 1 度だけ開いて、閉じない（M5Stack 公式の CoreS3 の SD の例と同じ形: SPI.begin → SD.begin、画面はそのまま使える）。
// 前の版は使い終わるたびに SPI.end() と M5.Display.init() をしていたが、SPI.end() が画面と共有のバスを手放し、
// その後の描画で止まった（2026-12-06 実機: "[sd] card=1" の直後に画面もシリアルも止まる）。
inline bool g_tried = false;
inline bool begin() {
  if (g_open) return true;
  if (!g_tried) { SPI.begin(kSck, kMiso, kMosi, kCs); g_tried = true; }
  if (g_fast) {
    g_open = SD.begin(kCs, SPI, kHzFast) && SD.cardType() != CARD_NONE;
    if (g_open) return true;
    SD.end();
  }
  g_open = SD.begin(kCs, SPI, kHz) && SD.cardType() != CARD_NONE;
  return g_open;
}

// 使い終わり。カードは開いたままにする（抜かれたら次の begin() で読み直す）。バスも画面も触らない
inline void end() {}

// /apps を読んで一覧にする。カードが無い・/apps が無い・読めない項目は出さない（SD が無いときは空）。
// 返り値: カードが読めたか（読めても /apps が無ければ一覧は空）
inline bool scan(std::vector<sdcat::App> &out) {
  sdlock::Guard guard;
  out.clear();
  if (!begin()) { end(); return false; }
  File root = SD.open("/apps");
  if (root && root.isDirectory()) {
    for (File d = root.openNextFile(); d; d = root.openNextFile()) {
      if (!d.isDirectory()) { d.close(); continue; }
      std::string id = d.name();
      size_t sl = id.rfind('/');
      if (sl != std::string::npos) id = id.substr(sl + 1);
      d.close();
      if (!sdcat::validId(id)) continue;
      File j = SD.open(sdcat::jsonPath(id).c_str());
      File b = SD.open(sdcat::binPath(id).c_str());
      if (!j || !b || b.isDirectory()) { if (j) j.close(); if (b) b.close(); continue; }
      JsonDocument doc;
      bool okJson = !deserializeJson(doc, j);
      uint32_t sz = (uint32_t)b.size();
      j.close();
      b.close();
      if (!okJson || sz < sdcat::kMinImage) continue;
      sdcat::App a;
      a.id = id;
      a.name = doc["name"] | "";
      a.version = doc["version"] | "";
      bool vs = true;
      a.sha256 = sdcat::normSha(doc["sha256"] | "", vs);
      a.size = sz;
      a.description = doc["description"] | "";
      a.icon = sdcat::decodeIcon(doc["icon"] | "");
      a.color = doc["color"] | "";
      if (a.name.empty() || a.version.empty() || !vs) continue;
      out.push_back(a);
    }
    root.close();
  }
  end();
  return true;
}

// app.bin を PSRAM へ全部読む（1 つの SD セッション）。成功なら buf（呼び出し側が free）と、数えた sha256（16 進）を返し、空の文字列。失敗は理由。
inline String load(const sdcat::App &a, uint8_t *&buf, String &shaOut) {
  sdlock::Guard guard;
  buf = nullptr;
  buf = (uint8_t *)ps_malloc(a.size);
  if (!buf) return "メモリが足りません（アプリが大きすぎます）";
  String err;
  if (!begin()) err = "SD カードを読めません";
  File f;
  if (err.isEmpty()) {
    f = SD.open(sdcat::binPath(a.id).c_str());
    if (!f || (uint32_t)f.size() != a.size) err = "app.bin のサイズが違います";
  }
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  size_t done = 0;
  uint32_t last = millis();
  while (err.isEmpty() && done < a.size) {
    int n = f.read(buf + done, min((size_t)32768, (size_t)(a.size - done)));
    if (n <= 0) { err = "SD カードの読み込みに失敗しました"; break; }
    mbedtls_sha256_update(&sha, buf + done, n);
    done += n;
    last = millis();
    (void)last;
  }
  uint8_t d[32];
  mbedtls_sha256_finish(&sha, d);
  mbedtls_sha256_free(&sha);
  if (f) f.close();
  end();   // 画面を取り戻す（ここから先は画面を更新してよい）
  if (err.isEmpty()) shaOut = installer::hex(d);
  if (err.isEmpty() && a.sha256.length() && shaOut != a.sha256.c_str()) err = "sha256 が app.json と一致しません（SD のアプリが壊れています）";
  if (!err.isEmpty()) { free(buf); buf = nullptr; }
  return err;
}

}  // namespace sdstore
