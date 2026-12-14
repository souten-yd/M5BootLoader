// 同じ計測を OS（フラッシュから実行）とアプリ（PSRAM から実行）の両方へ入れて比べる。
// static にして、アプリ側の写しが OS の同じ名前の関数に置き換わらないようにする（ELF の記号は OS が優先される）。
#pragma once
#include <M5Unified.h>

namespace bench {

// 整数の計算（分岐と表引き。コードの取り出しの速さが効く）。戻り値は結果の要約（最適化で消されないように）
static __attribute__((noinline)) uint32_t cpu(uint32_t rounds) {
  static uint8_t tbl[256];
  for (int i = 0; i < 256; i++) tbl[i] = (uint8_t)(i * 167 + 13);
  uint32_t x = 2463534242u, acc = 0;
  for (uint32_t r = 0; r < rounds; r++) {
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    uint8_t b = tbl[x & 255];
    if (b & 1) acc += b; else acc ^= (x >> 8);
    switch (b & 3) { case 0: acc += 3; break; case 1: acc -= 7; break; case 2: acc ^= 0x55; break; default: acc += x & 15; }
  }
  return acc;
}

// 描画（スプライトへ描いて画面へ送る）。frames 回の所要時間（µs）を返す
static __attribute__((noinline)) uint32_t draw(M5GFX &d, int frames) {
  int w = d.width() < 240 ? d.width() : 240, h = d.height() < 240 ? d.height() : 240;
  M5Canvas c(&d);
  c.setPsram(false);
  if (!c.createSprite(w, h)) { c.setPsram(true); if (!c.createSprite(w, h)) return 0; }
  uint32_t t0 = micros();
  for (int f = 0; f < frames; f++) {
    c.fillScreen(TFT_BLACK);
    for (int i = 0; i < 24; i++) {
      int x = (f * 7 + i * 31) % w, y = (f * 5 + i * 47) % h;
      c.fillRect(x, y, 20, 20, (uint16_t)(i * 2731 + f * 97));
      c.drawLine(0, (i * 10 + f) % h, w - 1, (h - 1 - i * 10 - f + h * 4) % h, TFT_WHITE);
    }
    c.setCursor(4, 4);
    c.printf("frame %d", f);
    c.pushSprite((d.width() - w) / 2, (d.height() - h) / 2);
  }
  uint32_t us = micros() - t0;
  c.deleteSprite();
  return us;
}

}  // namespace bench
