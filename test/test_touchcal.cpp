// タッチの補正の計算（src/touchcal.h）の試験。
// 目的: 既知のずれ・倍率を与えた点から係数を戻せること・叩き損ねを拒むこと・恒等のとき何も変えないこと・画面の範囲へ丸めること。
// 根拠: 2026-12-09 利用者「StopWatch の画面下部のタッチ位置が悪い」。補正が誤って画面を壊す（暴走した係数・叩き損ねの採用）のを防ぐ。
#include "../src/touchcal.h"
#include <cmath>
#include "check.h"

using namespace touchcal;

static bool near(float a, float b, float e = 0.01f) { return std::fabs(a - b) <= e; }

// 真の補正 (ax,bx,ay,by) の逆を生の座標として作る: 生 = (目標 - b) / a
static void makeRaw(const Pt *tg, float ax, float bx, float ay, float by, Pt *raw) {
  for (int i = 0; i < kN; i++) raw[i] = {(tg[i].x - bx) / ax, (tg[i].y - by) / ay};
}

int main() {
  Pt tg[kN], raw[kN];

  SECTION("目標点");
  targets(true, 466, 466, tg);
  CHECK(tg[0].x == 233 && tg[0].y == 233);
  for (int i = 1; i < kN; i++) CHECK(near(dist(tg[i].x, tg[i].y, 233, 233), 170.0f));   // 円の内側
  targets(false, 320, 240, tg);
  CHECK(tg[0].x == 160 && tg[0].y == 120);
  CHECK(tg[1].x == 36 && tg[1].y == 36 && tg[4].x == 284 && tg[4].y == 204);

  SECTION("既知のずれと倍率から係数を戻す");
  for (int round = 0; round < 2; round++) {
    targets(round, round ? 466 : 320, round ? 466 : 240, tg);
    makeRaw(tg, 1.08f, -12.0f, 0.93f, 20.0f, raw);
    Result r = solve(tg, raw, kN);
    CHECK(r.why == Why::Ok);
    CHECK(near(r.cal.ax, 1.08f, 0.001f) && near(r.cal.bx, -12.0f, 0.1f));
    CHECK(near(r.cal.ay, 0.93f, 0.001f) && near(r.cal.by, 20.0f, 0.1f));
    CHECK(r.errBefore > 5 && r.errAfter < 0.1f);
    CHECK(r.cal.set);
  }

  SECTION("ずれだけ・倍率だけ");
  targets(true, 466, 466, tg);
  makeRaw(tg, 1, 15, 1, -25, raw);
  Result r = solve(tg, raw, kN);
  CHECK(r.why == Why::Ok && near(r.cal.ax, 1) && near(r.cal.bx, 15, 0.1f) && near(r.cal.by, -25, 0.1f));

  SECTION("ふつうの揺れ（±3px）は最小二乗で均される");
  targets(false, 320, 240, tg);
  makeRaw(tg, 1.0f, 0.0f, 1.0f, 0.0f, raw);
  const float jx[kN] = {2, -3, 3, -2, 1}, jy[kN] = {-1, 3, -2, 2, -3};
  for (int i = 0; i < kN; i++) { raw[i].x += jx[i]; raw[i].y += jy[i]; }
  r = solve(tg, raw, kN);
  CHECK(r.why == Why::Ok && r.errAfter <= r.errBefore + 0.001f && r.errAfter < 4.0f);

  SECTION("叩き損ねを拒む");
  makeRaw(tg, 1, 0, 1, 0, raw);
  raw[2].x += 150;   // 目標から遠すぎる
  CHECK(solve(tg, raw, kN).why == Why::TooFar);
  makeRaw(tg, 1, 0, 1, 0, raw);
  raw[3].y -= 101;
  CHECK(solve(tg, raw, kN).why == Why::TooFar);
  // 倍率が範囲の外（0.7 倍: 生の座標が画面の中央へ縮んだ）
  targets(true, 466, 466, tg);
  for (int i = 0; i < kN; i++) raw[i] = {233 + (tg[i].x - 233) * 0.7f, 233 + (tg[i].y - 233) * 0.7f};
  r = solve(tg, raw, kN);
  CHECK(r.why == Why::BadScale || r.why == Why::TooFar);
  // 倍率 0.79（範囲の外）で遠すぎない: 目標の端 170 のずれは 36px
  for (int i = 0; i < kN; i++) raw[i] = {233 + (tg[i].x - 233) / 0.79f, 233 + (tg[i].y - 233) / 0.79f};
  CHECK(solve(tg, raw, kN).why == Why::BadScale);
  for (int i = 0; i < kN; i++) raw[i] = {233 + (tg[i].x - 233) / 1.26f, 233 + (tg[i].y - 233) / 1.26f};
  CHECK(solve(tg, raw, kN).why == Why::BadScale);
  // 全部同じ所を叩いた（分散 0）
  for (int i = 0; i < kN; i++) raw[i] = {233, 233};
  CHECK(solve(tg, raw, kN).why == Why::TooFar);   // 遠い目標があるので叩き損ね
  float same[3] = {50, 50, 50}, tv[3] = {10, 20, 30}, fa, fb;
  CHECK(!fit1(same, tv, 3, fa, fb));   // 分散 0 の軸は解けない
  Pt t3[3] = {{100, 100}, {100, 100}, {100, 100}}, r3[3] = {{100, 100}, {100, 100}, {100, 100}};
  CHECK(solve(t3, r3, 3).why == Why::Degenerate);
  // 一様に 70px ずれた（遠すぎはしないが、補正が 60px を超えて動かす）
  makeRaw(tg, 1, 0, 1, 0, raw);
  for (int i = 0; i < kN; i++) { raw[i].x += 50; raw[i].y += 50; }
  CHECK(solve(tg, raw, kN).why == Why::BadShift);
  CHECK(solve(tg, raw, 2).why == Why::Degenerate);   // 点が足りない
  Result bad = solve(tg, raw, kN);
  CHECK(!bad.cal.set);   // 不採用のときは補正を返さない

  SECTION("恒等のとき何も変えない");
  Cal id;
  int x = 123, y = 456;
  apply(id, x, y, 466, 466);
  CHECK(x == 123 && y == 456);
  x = 9999; y = -5;
  apply(id, x, y, 466, 466);
  CHECK(x == 9999 && y == -5);   // 補正なしは丸めもしない
  targets(false, 320, 240, tg);
  makeRaw(tg, 1, 0, 1, 0, raw);
  r = solve(tg, raw, kN);
  CHECK(r.why == Why::Ok && near(r.cal.ax, 1, 1e-4f) && near(r.cal.bx, 0, 1e-3f) && r.errAfter < 0.01f);
  x = 77; y = 88;
  apply(r.cal, x, y, 320, 240);
  CHECK(x == 77 && y == 88);

  SECTION("補正をかける・範囲の丸め");
  Cal c;
  c.ax = 1.1f; c.bx = -10; c.ay = 0.9f; c.by = 5; c.set = true;
  x = 100; y = 100;
  apply(c, x, y, 320, 240);
  CHECK(x == 100 && y == 95);
  x = 0; y = 0;
  apply(c, x, y, 320, 240);
  CHECK(x == 0 && y == 5);       // -10 は 0 へ
  x = 319; y = 239;
  apply(c, x, y, 320, 240);
  CHECK(x == 319 && y == 220);   // 340.9 は 319 へ
  Cal d;
  d.ax = 1; d.bx = 30; d.ay = 1; d.by = -30; d.set = true;
  x = 300; y = 10;
  apply(d, x, y, 320, 240);
  CHECK(x == 319 && y == 0);
  DONE();
}
