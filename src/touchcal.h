// タッチの補正の計算（純粋な関数。機器にも画面にも触らない）。設計: docs/design.md 22 章。試験: test/test_touchcal.cpp
// 画面の既知の目標点と、利用者が叩いた生の座標から、軸ごとの 1 次の補正 x' = ax*x + bx, y' = ay*y + by を最小二乗で求める。
// 叩き損ねは採らず、理由（Why）を返す（画面の文言は strings.h）。補正の前後の平均誤差（目標との距離の平均・px）も返す。
#pragma once
#include <cmath>

namespace touchcal {

constexpr int kN = 5;                 // 目標の数（中央＋上下左右）
constexpr float kMaxFar = 100.0f;     // 叩いた点が目標からこれより遠い（補正の前）なら叩き損ね
constexpr float kScaleMin = 0.8f, kScaleMax = 1.25f;   // 倍率（ax・ay）の許す範囲
constexpr float kMaxShift = 60.0f;    // 補正がどの目標点でも動かしてよい量（px）。これを超える補正は採らない

struct Pt { float x, y; };

struct Cal {
  float ax = 1, bx = 0, ay = 1, by = 0;
  bool set = false;   // false = 補正なし（恒等）
};

enum class Why { Ok, Degenerate, TooFar, BadScale, BadShift };

struct Result {
  Why why = Why::Degenerate;
  Cal cal;
  float errBefore = 0, errAfter = 0;   // 平均誤差（px）
};

// 目標点。丸（StopWatch 466×466）は中心から半径 170 の上下左右と中心、四角（CoreS3 320×240）は四隅寄りと中心
inline void targets(bool round, int w, int h, Pt out[kN]) {
  float cx = w / 2.0f, cy = h / 2.0f;
  out[0] = {cx, cy};
  if (round) {
    out[1] = {cx, cy - 170}; out[2] = {cx, cy + 170}; out[3] = {cx - 170, cy}; out[4] = {cx + 170, cy};
  } else {
    out[1] = {36, 36}; out[2] = {w - 36.0f, 36}; out[3] = {36, h - 36.0f}; out[4] = {w - 36.0f, h - 36.0f};
  }
}

// 1 軸の最小二乗: t = a*r + b。r の分散が 0 なら false
inline bool fit1(const float *r, const float *t, int n, float &a, float &b) {
  double sr = 0, st = 0;
  for (int i = 0; i < n; i++) { sr += r[i]; st += t[i]; }
  double mr = sr / n, mt = st / n, sxx = 0, sxy = 0;
  for (int i = 0; i < n; i++) { sxx += (r[i] - mr) * (r[i] - mr); sxy += (r[i] - mr) * (t[i] - mt); }
  if (sxx < 1e-6) return false;
  a = (float)(sxy / sxx);
  b = (float)(mt - a * mr);
  return true;
}

inline void applyF(const Cal &c, float &x, float &y) {
  if (!c.set) return;
  x = c.ax * x + c.bx;
  y = c.ay * y + c.by;
}

// 整数の座標へ補正をかけ、画面の範囲 [0,w-1]×[0,h-1] へ丸める。補正なしなら何も変えない
inline void apply(const Cal &c, int &x, int &y, int w, int h) {
  if (!c.set) return;
  float fx = (float)x, fy = (float)y;
  applyF(c, fx, fy);
  int ix = (int)lroundf(fx), iy = (int)lroundf(fy);
  x = ix < 0 ? 0 : (ix > w - 1 ? w - 1 : ix);
  y = iy < 0 ? 0 : (iy > h - 1 ? h - 1 : iy);
}

inline float dist(float ax, float ay, float bx, float by) { return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by)); }

// n 点（目標 tg と叩いた生の座標 raw）から補正を求める。n は 3 以上（通常 kN）
inline Result solve(const Pt *tg, const Pt *raw, int n) {
  Result r;
  float rx[16], ry[16], tx[16], ty[16];
  if (n < 3 || n > 16) { r.why = Why::Degenerate; return r; }
  for (int i = 0; i < n; i++) { rx[i] = raw[i].x; ry[i] = raw[i].y; tx[i] = tg[i].x; ty[i] = tg[i].y; }
  float eb = 0;
  for (int i = 0; i < n; i++) {
    float d = dist(raw[i].x, raw[i].y, tg[i].x, tg[i].y);
    if (d > kMaxFar) { r.why = Why::TooFar; return r; }
    eb += d;
  }
  r.errBefore = eb / n;
  Cal c;
  if (!fit1(rx, tx, n, c.ax, c.bx) || !fit1(ry, ty, n, c.ay, c.by)) { r.why = Why::Degenerate; return r; }
  c.set = true;
  if (c.ax < kScaleMin || c.ax > kScaleMax || c.ay < kScaleMin || c.ay > kScaleMax) { r.why = Why::BadScale; return r; }
  float ea = 0;
  for (int i = 0; i < n; i++) {
    float fx = raw[i].x, fy = raw[i].y;
    applyF(c, fx, fy);
    if (dist(fx, fy, raw[i].x, raw[i].y) > kMaxShift) { r.why = Why::BadShift; return r; }
    ea += dist(fx, fy, tg[i].x, tg[i].y);
  }
  r.errAfter = ea / n;
  r.cal = c;
  r.why = Why::Ok;
  return r;
}

}  // namespace touchcal
