// タッチの補正の保存（NVS 名前空間 cdtouch）。ランチャーが持ち主（書くのはここだけ）。アプリは shim/launcher_touch.h で読むだけ。
//   v(u8=1)・ax・bx・ay・by(float)。v が無い・1 でないときは補正なし（恒等）。他の名前空間には触れない。
#pragma once
#include <Preferences.h>
#include "touchcal.h"

namespace touchstore {

inline touchcal::Cal &current() {   // ランチャー自身の入力に使う今の補正（setup で load する）
  static touchcal::Cal c;
  return c;
}

inline touchcal::Cal load() {
  touchcal::Cal c;
  Preferences p;
  if (!p.begin("cdtouch", true)) return c;
  if (p.getUChar("v", 0) == 1) {
    c.ax = p.getFloat("ax", 1); c.bx = p.getFloat("bx", 0);
    c.ay = p.getFloat("ay", 1); c.by = p.getFloat("by", 0);
    c.set = true;
  }
  p.end();
  return c;
}

inline bool save(const touchcal::Cal &c) {
  Preferences p;
  if (!p.begin("cdtouch", false)) return false;
  p.putFloat("ax", c.ax); p.putFloat("bx", c.bx); p.putFloat("ay", c.ay); p.putFloat("by", c.by);
  p.putUChar("v", 1);   // 値を先に書き、最後に v（途中で切れても補正なしのまま）
  p.end();
  current() = c;
  current().set = true;
  return true;
}

inline bool clear() {
  Preferences p;
  if (!p.begin("cdtouch", false)) return false;
  p.clear();   // cdtouch の中だけ
  p.end();
  current() = touchcal::Cal();
  return true;
}

// ランチャーの入力に補正をかける
inline void fix(int &x, int &y, int w, int h) { touchcal::apply(current(), x, y, w, h); }

}  // namespace touchstore
