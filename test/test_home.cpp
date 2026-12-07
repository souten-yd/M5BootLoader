// ホーム（アイコン式）の配置と当たり判定の試験（src/ui.h の carousel*・grid*）。
// 目的: アイコンの画面の数値の約束を、描画なしで確かめる（2026-12-07 利用者: アイコン表示・両機種・指で押しやすく）。
//   - StopWatch（466 の丸）: カルーセルのアイコンは、止まっているときも滑っている途中も、すべて円の内側。
//     中央が最も大きく、遠いほど小さい。中央と隣は当たりが 48px 以上で、重ならない。端で回る。
//   - CoreS3（320×240）: 3×2 の格子。タイルの当たりは 48px 以上・画面の内側・重ならない。上の帯・下の帯と重ならない。
//   - なぞりの向き（縦＝リスト・横＝ホーム）の判定。
// 根拠: 丸い画面は円の外が見えない・押せない。指で押す的は 48px 以上（依頼の目安）。
// ほかの試験との違い: test_ui / test_cores3_ui は行のリストと帯。ここはホームだけ。
#include <cmath>
#include "../src/ui.h"
#include "check.h"

using namespace ui;

static bool iconInsideCircle(const Board &b, const IconPos &p, double margin) {
  // 丸いアイコン（直径 size）が、画面の円（半径 w/2 - margin）の内側か
  return std::hypot(p.cx - b.w / 2.0, p.cy - b.h / 2.0) + p.size / 2.0 <= b.w / 2.0 - margin;
}

int main() {
  const Board &b = kStopWatch;
  SECTION("カルーセル: 止まっているとき");
  {
    auto v = carouselIcons(b, 7, 3);
    CHECK(v.size() == 5);                                   // 中央と左右 2 つずつ
    CHECK(v.back().rel == 0 && v.back().item == 3);         // 最後に描く（手前）のが中央
    CHECK(v.back().cx == b.w / 2 && v.back().size >= 120);  // 中央・大きい
    for (auto &p : v) {
      CHECK(iconInsideCircle(b, p, 2));
      CHECK(p.cy - p.size / 2 >= 100);                      // 上の時刻・電池（〜84）と重ならない
      CHECK(p.cy + p.size / 2 <= 262);                      // 下の名前（270〜）と重ならない
    }
    for (size_t i = 1; i < v.size(); i++) CHECK(v[i - 1].size <= v[i].size);   // 遠い順（小さい順）
    // 端: 左に何も無い・右だけ
    auto e = carouselIcons(b, 7, 0);
    CHECK(e.size() == 3);
    for (auto &p : e) CHECK(p.rel >= 0);
    CHECK(carouselIcons(b, 1, 0).size() == 1);              // メニューだけ（アプリなし）
    CHECK(carouselIcons(b, 0, 0).empty());
  }
  SECTION("カルーセル: 滑っている途中も円の内側・左右対称");
  {
    for (int step = -20; step <= 20; step++) {
      float sh = step / 10.0f;
      for (auto &p : carouselIcons(b, 9, 4, sh)) CHECK(iconInsideCircle(b, p, 0));
    }
    int x1, y1, s1, x2, y2, s2;
    carouselAt(b, 1.0f, x1, y1, s1);
    carouselAt(b, -1.0f, x2, y2, s2);
    CHECK(x1 - b.w / 2 == b.w / 2 - x2 && y1 == y2 && s1 == s2);
    carouselAt(b, 0.5f, x2, y2, s2);                         // 途中は間の大きさ
    int x0, y0, s0;
    carouselAt(b, 0.0f, x0, y0, s0);
    CHECK(s2 < s0 && s2 > s1 && x2 > x0 && x2 < x1);
  }
  SECTION("カルーセル: タップの当たり");
  {
    auto v = carouselIcons(b, 7, 3);
    for (size_t k = 0; k < v.size(); k++) {
      int hit = carouselHit(b, v, v[k].cx, v[k].cy);
      CHECK(hit == (int)k);                                 // 各アイコンの中心は、そのアイコン
    }
    const IconPos &c = v.back();
    CHECK(v[carouselHit(b, v, c.cx - c.size / 2 + 2, c.cy)].rel == 0);   // 中央の縁は中央（隣より手前）
    CHECK(carouselHit(b, v, b.w / 2, 300) == -1);            // 名前のあたりはアイコンではない
    CHECK(carouselHit(b, v, b.w / 2, 40) == -1);             // 上の時刻も
    // いちばん小さいアイコンも 48px 以上の当たり
    const IconPos &f = v.front();
    CHECK(carouselHit(b, v, f.cx, f.cy + 24) >= 0 && carouselHit(b, v, f.cx, f.cy - 24) >= 0);
  }
  SECTION("カルーセル: 選択の移動（端で回る）と動きの始まり");
  {
    float sh = 9;
    CHECK(carouselMove(5, 0, +1, sh) == 1 && sh == 1.0f);    // 1 つ右から滑ってくる
    CHECK(carouselMove(5, 1, -1, sh) == 0 && sh == -1.0f);
    CHECK(carouselMove(5, 4, +1, sh) == 0 && sh == 0.0f);    // 回り込みは滑らせない
    CHECK(carouselMove(5, 0, -1, sh) == 4 && sh == 0.0f);
    CHECK(carouselMove(5, 1, +2, sh) == 3 && sh == 2.0f);    // 2 つ先のアイコンをタップ
    CHECK(carouselMove(1, 0, +1, sh) == 0 && sh == 0.0f);
    CHECK(carouselMove(0, 0, +1, sh) == 0);
    CHECK(easeOut(0) == 0 && easeOut(1) == 1 && easeOut(2) == 1 && easeOut(-1) == 0);
    CHECK(easeOut(0.5f) > 0.5f);                             // 始めが速い
    for (int i = 1; i <= 10; i++) CHECK(easeOut(i / 10.0f) >= easeOut((i - 1) / 10.0f));
  }

  const Board &c = kCoreS3;
  SECTION("格子: 3×2・当たり 48px 以上・画面の内側・帯と重ならない");
  {
    CHECK(gridCellW(c) >= 48 && gridCellH(c) >= 48);
    auto cs = gridCells(c, 20, 0);
    CHECK(cs.size() == 6);
    for (size_t i = 0; i < cs.size(); i++) {
      const Rect &r = cs[i].r;
      CHECK(cs[i].item == (int)i);
      CHECK(r.x >= 0 && r.x + r.w <= c.w);
      CHECK(r.y >= kGridTop && r.y + r.h <= c.h - kGridStrip);
      CHECK(gridHit(cs, r.x + r.w / 2, r.y + r.h / 2) == (int)i);
      CHECK(gridHit(cs, r.x, r.y) == (int)i && gridHit(cs, r.x + r.w - 1, r.y + r.h - 1) == (int)i);   // 端まで・重なりなし
      CHECK(r.h >= 6 + 56 + 4 + 16);                         // アイコン 56 と名前 16px が入る
    }
    CHECK(gridHit(cs, 160, 10) == -1 && gridHit(cs, 160, 235) == -1);   // 上の帯・下の帯はタイルではない
  }
  SECTION("格子: ページ");
  {
    CHECK(gridPages(0) == 1 && gridPages(1) == 1 && gridPages(6) == 1 && gridPages(7) == 2 && gridPages(13) == 3);
    auto p1 = gridCells(c, 8, 1);
    CHECK(p1.size() == 2 && p1[0].item == 6 && p1[1].item == 7);
    CHECK(p1[0].r.x == gridCells(c, 8, 0)[0].r.x && p1[0].r.y == kGridTop);   // 2 ページ目も左上から
    CHECK(gridCells(c, 8, 2).empty());
    // 下の帯: 左 = 前のページ・右 = 次のページ・中央と 1 ページだけのときは何もしない
    CHECK(gridStripHit(c, 2, 20, 225) == -1 && gridStripHit(c, 2, 300, 225) == +1 && gridStripHit(c, 2, 160, 225) == 0);
    CHECK(gridStripHit(c, 1, 20, 225) == 0 && gridStripHit(c, 1, 300, 225) == 0);
    CHECK(gridStripHit(c, 2, 20, 150) == 0);                 // タイルの上では効かない
  }
  SECTION("なぞりの向き");
  {
    CHECK(swipeHorizontal(60, 10) && swipeHorizontal(-60, 30));
    CHECK(!swipeHorizontal(10, 60) && !swipeHorizontal(-20, -50));
    CHECK(!swipeHorizontal(40, 40));                         // 同じなら縦（リストの送りを優先）
  }
  DONE();
}
