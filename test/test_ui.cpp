// 画面の配置・フォーカス・長押し・タップの試験（src/ui.h）。
// 目的: 仕様（2026-12-06）の数値の約束を、描画なしで確かめる。
//   - 行の高さは 64px 以上（StopWatch）。1 画面に 3〜4 行。すべての矩形が丸の内側に収まる。
//   - 黄の短押し=次（端で先頭へ）・長押し=前（離す前に効く・繰り返す）。青の短押し=決定・長押し=戻る。
//   - タップは「最も近いボタン」。消灯から起こした押下は操作にしない。
// 根拠: M5Stack StopWatch は 466×466 の丸（M5GFX の CO5300）。丸の外へはみ出した部分は見えない・押せない。
#include <cmath>
#include "../src/ui.h"
#include "check.h"

using namespace ui;

static bool insideCircle(const Board &b, const Rect &r, double margin) {
  double R = b.w / 2.0 - margin;
  double cx = b.w / 2.0, cy = b.h / 2.0;
  int xs[2] = {r.x, r.x + r.w}, ys[2] = {r.y, r.y + r.h};
  for (int x : xs)
    for (int y : ys)
      if (std::hypot(x - cx, y - cy) > R) return false;
  return true;
}

int main() {
  const Board &b = kStopWatch;
  SECTION("StopWatch の配置: 丸の内側・行の高さ 64px 以上");
  for (int count : {0, 1, 2, 3, 4, 5, 9})
    for (int firstSlot : {0, 1})
      for (int top = 0; top <= std::max(0, count - 1); top++) {
        auto cs = cells(b, count, true, top, firstSlot);
        for (auto &c : cs) {
          CHECK(c.r.h >= 64);
          CHECK(insideCircle(b, c.r, 4));
          CHECK(c.r.x >= 0 && c.r.x + c.r.w <= b.w && c.r.w >= 280);
        }
        CHECK((int)cs.size() <= 4 && (int)cs.size() >= 1);
        for (size_t i = 0; i + 1 < cs.size(); i++) CHECK(cs[i].r.y + cs[i].r.h <= cs[i + 1].r.y);   // 重ならない
      }
  {
    auto cs = cells(b, 5, true, 0);
    CHECK(cs.size() == 4);   // 3 行＋固定の「戻る」
    printf("  行の矩形（x,y,w,h）:");
    for (auto &c : cs) printf(" [%d,%d,%d,%d%s]", c.r.x, c.r.y, c.r.w, c.r.h, c.pinned ? "*" : "");
    printf("\n  固定の行の下端 %d、早見の 1 行目 %d・2 行目 %d\n", cs.back().r.y + cs.back().r.h, b.hintY, b.hintY + b.hintDy);
    CHECK(cs.back().r.y + cs.back().r.h + 4 <= b.hintY - 8);   // 早見と行が重ならない
    // 早見・見出しの文字の幅（丸の内側）
    CHECK(textWidthAt(b, b.hintY, 16) >= 240);
    CHECK(textWidthAt(b, b.hintY + b.hintDy, 16) >= 240);
    CHECK(b.hintY + b.hintDy + 8 < b.h);
    CHECK(textWidthAt(b, b.titleY, 24) >= 200);
  }

  SECTION("CoreS3（四角）は全幅");
  {
    const Board &c = kCoreS3;
    for (auto &x : cells(c, 5, true, 0)) {
      CHECK(x.r.w == c.w - 2 * c.margin);
      CHECK(x.r.x >= 0 && x.r.y + x.r.h <= c.h);
    }
  }

  SECTION("フォーカス: 次・前・端で回る・見える位置へ送る");
  {
    ListNav n;
    n.setup(5, true, 3);   // 5 行＋固定
    std::vector<bool> en(5, true);
    CHECK(n.focus == 0 && n.top == 0);
    for (int i = 0; i < 3; i++) n.move(+1, en);
    CHECK(n.focus == 3 && n.top == 1);   // 3 行目の次は表示が 1 つ送られる
    n.move(+1, en); n.move(+1, en);
    CHECK(n.focus == 5);                 // 固定の行
    n.move(+1, en);
    CHECK(n.focus == 0 && n.top == 0);   // 端で先頭へ
    n.move(-1, en);
    CHECK(n.focus == 5);                 // 前は逆回り
    n.move(-1, en);
    CHECK(n.focus == 4 && n.top == 2);
    // 無効な行は飛ばす
    en[1] = false; en[2] = false;
    n.setup(5, true, 3);
    n.focus = 0; n.top = 0;
    n.move(+1, en);
    CHECK(n.focus == 3);
    // 固定の行が無い画面でも回る
    ListNav m;
    m.setup(2, false, 3);
    std::vector<bool> e2(2, true);
    m.move(+1, e2); m.move(+1, e2);
    CHECK(m.focus == 0);
    // 指で送る: 端で止まり、フォーカスは見える行へ寄る
    ListNav s;
    s.setup(8, true, 3);
    s.scroll(+2);
    CHECK(s.top == 2 && s.focus == 2);
    s.scroll(+99);
    CHECK(s.top == 5);
    s.scroll(-99);
    CHECK(s.top == 0);
    // 行が少ないときは送れない
    ListNav t;
    t.setup(2, true, 3);
    t.scroll(+1);
    CHECK(t.top == 0);
  }

  SECTION("ボタン: 短押しは離したとき・長押しは離す前に効く・繰り返す");
  {
    ButtonMachine a;
    CHECK(a.update(0, true) == BtnEv::None);
    CHECK(a.update(100, true) == BtnEv::None);
    CHECK(a.update(150, false) == BtnEv::Short);          // 短押し
    CHECK(a.update(200, false) == BtnEv::None);
    ButtonMachine l;
    l.update(1000, true);
    CHECK(l.update(1500, true) == BtnEv::None);
    CHECK(l.update(1600, true) == BtnEv::Long);           // 0.6 秒で、まだ押している間に
    CHECK(l.update(1700, true) == BtnEv::None);
    CHECK(l.update(1950, true) == BtnEv::Repeat);         // 押しっぱなしで繰り返す
    CHECK(l.update(2300, true) == BtnEv::Repeat);
    CHECK(l.update(2400, false) == BtnEv::None);          // 離しても短押しにならない
    ButtonMachine bb;
    bb.repeatMs = 0;                                      // 青（戻る）は繰り返さない
    bb.update(0, true);
    CHECK(bb.update(600, true) == BtnEv::Long);
    CHECK(bb.update(5000, true) == BtnEv::None);
    ButtonMachine w;                                      // 消灯から起こした押下は操作にしない
    w.update(0, true);
    w.swallowCurrent();
    CHECK(w.update(700, true) == BtnEv::None);
    CHECK(w.update(800, false) == BtnEv::None);
    CHECK(w.update(900, true) == BtnEv::None);            // 次の押下は普通に効く
    CHECK(w.update(950, false) == BtnEv::Short);
  }

  SECTION("タップ: 最も近いボタン・広げた当たり");
  {
    auto cs = cells(b, 5, true, 0);
    for (size_t k = 0; k < cs.size(); k++) CHECK(hitTest(b, cs, cs[k].r.x + cs[k].r.w / 2, cs[k].r.y + cs[k].r.h / 2) == (int)k);
    // 行と行のすき間（4px）の中央は、近い方へ
    int gapY = cs[0].r.y + cs[0].r.h + 1;
    int h = hitTest(b, cs, 233, gapY);
    CHECK(h == 0 || h == 1);
    // 矩形の外 18px までは当たる。それを超えると外れる
    CHECK(hitTest(b, cs, cs[0].r.x + 10, cs[0].r.y - 18) == 0);
    CHECK(hitTest(b, cs, cs[0].r.x + 10, cs[0].r.y - 19) == -1);
    CHECK(hitTest(b, cs, 2, 2) == -1);
  }
  DONE();
}
