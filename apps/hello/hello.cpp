// M5OS の試しの ELF アプリ。OS の M5（画面・ボタン）をそのまま使い、同じ計測（os/bench/bench.h）を PSRAM の上のコードで行う。
// ビルド: python3 tools/elfapp.py --env os_stopwatch --out .pio/elfapp/hello-stopwatch.elf apps/hello/hello.cpp
#include <M5Unified.h>
#include "bench/bench.h"

extern "C" int app_main(int argc, char **argv) {
  const char *board = argc > 1 ? argv[1] : "?";
  auto &d = M5.Display;
  d.fillScreen(TFT_NAVY);
  d.setTextDatum(middle_center);
  d.setFont(&fonts::lgfxJapanGothic_24);
  d.setTextColor(TFT_WHITE);
  d.drawString("ELF アプリ", d.width() / 2, d.height() / 2 - 30);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.drawString(String("board=") + board, d.width() / 2, d.height() / 2 + 10);
  Serial.printf("[hello] start board=%s\n", board);
  delay(800);

  uint32_t t0 = micros();
  uint32_t r = bench::cpu(2000000);
  uint32_t cpuUs = micros() - t0;
  uint32_t drawUs = bench::draw(d, 60);
  Serial.printf("[bench] elf cpu %u us (r=%u) draw60 %u us (%.1f fps)\n", (unsigned)cpuUs, (unsigned)r, (unsigned)drawUs, drawUs ? 60e6 / drawUs : 0.0);

  d.fillScreen(TFT_BLACK);
  d.drawString(String("cpu ") + cpuUs / 1000 + "ms", d.width() / 2, d.height() / 2 - 20);
  d.drawString(String("描画 ") + (drawUs ? 60e6 / drawUs : 0.0) + " fps", d.width() / 2, d.height() / 2 + 10);
  d.drawString("ボタン/タップで OS へ", d.width() / 2, d.height() / 2 + 40);
  uint32_t t1 = millis();
  while (millis() - t1 < 15000) {
    M5.update();
    if (M5.BtnA.wasClicked() || (M5.Touch.getCount() && M5.Touch.getDetail().wasClicked())) break;
    delay(10);
  }
  Serial.println("[hello] return");
  return 0;
}
