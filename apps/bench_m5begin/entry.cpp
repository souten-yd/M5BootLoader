// M5OS の計測用アプリ: M5.begin() の部品ごとの時間を測る（docs/os.md 11 章）。シリアルに結果を出して戻る
#include <M5Unified.h>
#include <Preferences.h>

static uint32_t timeBegin(bool imu, bool spk, bool mic, bool rtc, bool led) {
  auto c = M5.config();
  c.internal_imu = imu;
  c.internal_spk = spk;
  c.internal_mic = mic;
  c.internal_rtc = rtc;
  c.led_brightness = led ? 64 : 0;
  uint32_t t = millis();
  M5.begin(c);
  return millis() - t;
}

extern "C" int app_main(int, char **) {
  Serial.begin(115200);
  uint32_t t0 = millis();
  uint32_t all = timeBegin(true, true, true, true, true);
  uint32_t tDisp = millis();
  M5.Display.fillScreen(TFT_BLACK);
  tDisp = millis() - tDisp;
  uint32_t t = millis();
  M5.Imu.begin();
  uint32_t imu = millis() - t;
  t = millis();
  M5.Speaker.begin();
  uint32_t spk = millis() - t;
  t = millis();
  M5.Mic.begin();
  uint32_t mic = millis() - t;
  t = millis();
  M5.Rtc.begin(&M5.In_I2C);
  uint32_t rtc = millis() - t;
  t = millis();
  M5.Display.init();
  uint32_t disp = millis() - t;
  char buf[200];
  snprintf(buf, sizeof buf, "start=%u all=%u fill=%u imu=%u spk=%u mic=%u rtc=%u dispinit=%u", (unsigned)t0, (unsigned)all, (unsigned)tDisp, (unsigned)imu,
           (unsigned)spk, (unsigned)mic, (unsigned)rtc, (unsigned)disp);
  Serial.printf("[bench] %s\n", buf);
  Preferences p;
  if (p.begin("bench", false)) { p.putString("m5begin", buf); p.end(); }
  delay(3000);
  return 0;
}
