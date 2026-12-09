// アプリ用: ランチャーが保存したタッチの補正を読んで、座標にかける（読み取り専用。アプリは書かない）。設計: docs/design.md 22 章
// 使い方: M5.Touch の座標をゲーム・画面の判定に使う直前に launcher::touchFix(x, y) をかける（app-guide.md 2.2）。
//   auto t = M5.Touch.getDetail(); int x = t.x, y = t.y; launcher::touchFix(x, y);
// 補正が無い（ランチャーで補正していない・古いランチャー）ときは何もしない。NVS 名前空間 cdtouch の v(u8=1)・ax・bx・ay・by(float)。
#pragma once
#include <Arduino.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <math.h>

namespace launcher {

struct TouchCal { float ax = 1, bx = 0, ay = 1, by = 0; bool set = false; };

// 1 回だけ NVS から読む（以後はキャッシュ）。補正が無ければ set = false
inline TouchCal touchCal() {
  static bool loaded = false;
  static TouchCal c;
  if (loaded) return c;
  loaded = true;
  Preferences p;
  if (p.begin("cdtouch", true)) {
    if (p.getUChar("v", 0) == 1) {
      c.ax = p.getFloat("ax", 1); c.bx = p.getFloat("bx", 0);
      c.ay = p.getFloat("ay", 1); c.by = p.getFloat("by", 0);
      // 壊れた値で画面を押せなくならないよう、倍率が 0.5〜2 の外・ずれが ±160px 以上なら捨てて恒等（補正なし）にする
      bool sane = c.ax >= 0.5f && c.ax <= 2.0f && c.ay >= 0.5f && c.ay <= 2.0f && fabsf(c.bx) < 160.0f && fabsf(c.by) < 160.0f;
      if (sane) c.set = true;
      else c = TouchCal();
    }
    p.end();
  }
  return c;
}

// 補正をかける。無ければ何もしない。かけたら画面の範囲 [0,幅-1]×[0,高さ-1] へ丸める
inline void touchFix(int &x, int &y) {
  const TouchCal c = touchCal();
  if (!c.set) return;
  int ix = (int)lroundf(c.ax * (float)x + c.bx), iy = (int)lroundf(c.ay * (float)y + c.by);
  int w = M5.Display.width(), h = M5.Display.height();
  x = ix < 0 ? 0 : (ix > w - 1 ? w - 1 : ix);
  y = iy < 0 ? 0 : (iy > h - 1 ? h - 1 : iy);
}

}  // namespace launcher
