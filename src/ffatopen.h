// 本体の FAT（区画 ffat）を開く。マウントに失敗したときに「作り直し（format）」で中のアプリを消さないための 1 か所。
// 根拠（2026-12-19）: FFat.begin(true) はマウントに失敗すると区画を消して作り直す。起動の途中の一時的な失敗（メモリ不足・読み取りの失敗）で
//   置いてあるアプリが全部消える危険があった。作り直してよいのは「区画の先頭が全部 0xFF＝まだ一度も作られていない」ときだけ（OS の最初の起動・
//   os_install.py が ffat を消して入れ直した直後）。壊れていて 0xFF でないときは開けないまま知らせる（消さない）。
//   アプリを起動する経路（osRunEarly）は g_allowFormat=false で、空でも作り直さない（作り直しは 10 秒ほどかかり、起動が止まって見える。一覧の画面で行う）。
#pragma once
#include <Arduino.h>
#include <FFat.h>
#include <esp_partition.h>
#include "osplan.h"

namespace ffatopen {

inline bool g_allowFormat = true;

inline bool partitionBlank() {
  const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "ffat");
  if (!p) return false;
  uint8_t b[256];
  for (uint32_t off = 0; off < 4096; off += sizeof(b)) {
    if (esp_partition_read(p, off, b, sizeof(b)) != ESP_OK) return false;
    if (!osplan::allFF(b, sizeof(b))) return false;
  }
  return true;
}

inline bool mount() {
  if (FFat.begin(false, "/ffat", 8, "ffat")) return true;
  if (!g_allowFormat) {
    Serial.println("[os] ffat: マウントできません（作り直さない経路）");
    return false;
  }
  if (!partitionBlank()) {
    Serial.println("[os] ffat: マウントできません。区画が空ではないので作り直しません（中のアプリを守る）");
    return false;
  }
  Serial.println("[os] ffat: 空の区画なので作り直します");
  return FFat.begin(true, "/ffat", 8, "ffat");
}

}  // namespace ffatopen
