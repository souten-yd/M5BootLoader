// USB ストレージ（CoreS3）: SD を PC にドライブとして見せる。TinyUSB の MSC（SD のセクタを直接読み書き）。設計: docs/design.md 15 章。
// 方式: ランチャーは USB-Serial-JTAG のまま（ARDUINO_USB_MODE=1）で、このモードに入ったときだけ USB.begin()（= USB-OTG へ PHY を切り替える）。
//   - その間、USB シリアル（書き込み・命令）は切れる。終了は「ドライブの取り外し（イジェクト）」か画面の「終了」。
//   - 終了したら PHY を USB-Serial-JTAG へ戻して再起動する（arduino-esp32 の usb_switch_to_cdc_jtag と同じ手順。その関数は static で呼べないので写した）。
//     再起動しないと USB-Serial-JTAG が戻らない（esp-idf#9826・arduino-esp32#10857）。戻らなければリセットの長押し（CoreS3）で電源が入り直る。
//   - SD は MSC の間ランチャーが触らない（FAT を PC が書くため）。終了時に SD を切り離して再起動するので、ランチャー側のキャッシュは残らない。
#pragma once
#if defined(BOARD_CORES3)
#include <Arduino.h>
#include <SD.h>
#include <USB.h>
#include <USBMSC.h>
#include <soc/rtc_cntl_reg.h>
#include <soc/usb_serial_jtag_reg.h>
#include "sdlock.h"
#include "sdstore.h"

extern "C" esp_err_t deinit_usb_hal(void);

namespace usbmsc {

inline USBMSC msc;
inline volatile bool ejected = false;
inline volatile uint32_t lastIo = 0;
inline volatile uint32_t ioBytes = 0;
inline bool active = false;
inline uint32_t sectors = 0, sectorSize = 512;

inline int32_t onRead(uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize) {
  if (offset != 0 || bufsize % sectorSize) return -1;
  sdlock::Guard g;
  uint8_t *b = (uint8_t *)buffer;
  for (uint32_t i = 0; i < bufsize / sectorSize; i++)
    if (!SD.readRAW(b + i * sectorSize, lba + i)) return -1;
  lastIo = millis();
  ioBytes += bufsize;
  return bufsize;
}
inline int32_t onWrite(uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize) {
  if (offset != 0 || bufsize % sectorSize) return -1;
  sdlock::Guard g;
  for (uint32_t i = 0; i < bufsize / sectorSize; i++)
    if (!SD.writeRAW(buffer + i * sectorSize, lba + i)) return -1;
  lastIo = millis();
  ioBytes += bufsize;
  return bufsize;
}
inline bool onStartStop(uint8_t, bool start, bool loadEject) {
  if (loadEject && !start) ejected = true;   // PC が取り外した（安全な取り外し）
  return true;
}

// 開始。SD が読めなければ false（USB は切り替えない）。成功すると USB シリアルは切れる
inline bool begin() {
  if (!sdstore::begin()) return false;
  sectors = SD.numSectors();
  sectorSize = SD.sectorSize();
  if (!sectors || !sectorSize) return false;
  msc.vendorID("M5Boot");
  msc.productID("SD Card");
  msc.productRevision("1.0");
  msc.onRead(onRead);
  msc.onWrite(onWrite);
  msc.onStartStop(onStartStop);
  msc.isWritable(true);
  msc.mediaPresent(true);
  if (!msc.begin(sectors, (uint16_t)sectorSize)) return false;
  ejected = false;
  ioBytes = 0;
  lastIo = millis();
  USB.productName("M5BootLoader SD");
  USB.begin();
  active = true;
  return true;
}

// 終わり: SD を切り離し、PHY を USB-Serial-JTAG へ戻して再起動する（戻らない）
[[noreturn]] inline void finishAndRestart() {
  msc.mediaPresent(false);
  delay(100);
  msc.end();
  sdstore::unmount();
  deinit_usb_hal();
  CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, (RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL | RTC_CNTL_USB_PAD_ENABLE));
  CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_PHY_SEL);
  CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
  pinMode(19, OUTPUT_OPEN_DRAIN);   // D-: PC に取り外しを知らせる（バスのリセット）
  pinMode(20, OUTPUT_OPEN_DRAIN);   // D+
  digitalWrite(19, LOW);
  digitalWrite(20, LOW);
  delay(150);
  SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
  delay(50);
  esp_restart();
  for (;;) {}
}

}  // namespace usbmsc
#endif
