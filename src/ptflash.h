// 区画表・otadata・アプリの領域の生のフラッシュ操作（実機専用。表の計算は ptable.h）。
// 危ない領域（ブートローダー・区画表）への書き込み: この版の Arduino（pioarduino 55.03.313 = ESP-IDF 5.5）は
//   CONFIG_SPI_FLASH_DANGEROUS_WRITE_ABORTS=y（framework-arduinoespressif32-libs/esp32s3/sdkconfig:3145）で、そのままでは 0x8000 への
//   esp_flash_erase/write が abort する。esp_flash_set_dangerous_write_protection(chip, false) で書く間だけ解く
//   （spi_flash/include/esp_flash_internal.h:126 で宣言・qio_opi/libspi_flash.a に実体がある）。書いたら必ず戻す。
#pragma once
#include "psbuf.h"
#include <Arduino.h>
#include <esp_flash.h>
#include <esp_flash_internal.h>
#include <esp_partition.h>
#include <vector>
#include "ptable.h"

namespace ptflash {

inline bool readTable(uint8_t *buf4k) {
  return esp_flash_read(esp_flash_default_chip, buf4k, ptable::kTableOffset, ptable::kTableSize) == ESP_OK;
}

// 0x8000 の 4KB を消して書き、読み戻して一致を確かめる。一致しなければ書き直す（3 回まで）。
inline bool writeTable(const std::vector<uint8_t> &tbl) {
  if (tbl.size() != ptable::kTableSize) return false;
  esp_flash_set_dangerous_write_protection(esp_flash_default_chip, false);
  bool ok = false;
  PSBUF(back, ptable::kTableSize);
  for (int attempt = 0; attempt < 3 && !ok; attempt++) {
    if (esp_flash_erase_region(esp_flash_default_chip, ptable::kTableOffset, ptable::kTableSize) != ESP_OK) continue;
    if (esp_flash_write(esp_flash_default_chip, tbl.data(), ptable::kTableOffset, ptable::kTableSize) != ESP_OK) continue;
    if (esp_flash_read(esp_flash_default_chip, back, ptable::kTableOffset, ptable::kTableSize) != ESP_OK) continue;
    ok = memcmp(back, tbl.data(), ptable::kTableSize) == 0;
    Serial.printf("[pt] write attempt %d: %s\n", attempt + 1, ok ? "verified" : "MISMATCH");
  }
  esp_flash_set_dangerous_write_protection(esp_flash_default_chip, true);
  return ok;
}

// otadata を消す: 次の起動は工場の面（ランチャー）。区画表はブート時にしか読まれないので、書き換えたら必ず消して再起動する
inline void eraseOtadata() {
  const esp_partition_t *od = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (od) esp_partition_erase_range(od, 0, od->size);
}

inline bool rawErase(uint32_t off, uint32_t len) {
  return esp_flash_erase_region(esp_flash_default_chip, off, ptable::roundUp(len, 4096)) == ESP_OK;
}
inline bool rawWrite(uint32_t off, const uint8_t *p, size_t n) { return esp_flash_write(esp_flash_default_chip, p, off, n) == ESP_OK; }
inline bool rawRead(uint32_t off, uint8_t *p, size_t n) { return esp_flash_read(esp_flash_default_chip, p, off, n) == ESP_OK; }

}  // namespace ptflash
