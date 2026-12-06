// CoreS3（320×240・四角）の画面の配置の試験（src/ui.h の kCoreS3・barRects・barHit）。
// 目的: 仕様（2026-12-06）の数値の約束を、描画なしで確かめる。
//   - 行の高さは 48px 以上。画面の下に常に出す 4 つのボタン（前・次・決定・戻る）は高さ 44px 以上で、画面に収まる。
//   - 行と下のボタンは重ならない（行の当たりを広げた分も、ボタンの当たりと別の高さ）。見出しと行・本文と行も重ならない。
//   - 4 つのボタンは重ならず、指で押せる幅がある（70px 以上）。ボタンの間・上の縁は近い方へ当てる。
// 根拠: CoreS3 の画面は ILI9342C 320×240。FT6336 のタッチは画面の端まで押せる。指の腹は 44〜48px（Apple・Material の最小の押す大きさ）。
#include "../src/ui.h"
#include "check.h"

using namespace ui;

int main() {
  const Board &c = kCoreS3;
  auto bar = barRects(c);
  int barTop = c.h - c.barH;

  SECTION("下のボタン: 4 つ・高さ 44px 以上・画面に収まる・重ならない");
  CHECK((int)bar.size() == kBarButtons && kBarButtons == 4);
  CHECK(c.barH >= 44);
  for (size_t i = 0; i < bar.size(); i++) {
    CHECK(bar[i].h >= 44 && bar[i].w >= 70);
    CHECK(bar[i].x >= 0 && bar[i].x + bar[i].w <= c.w && bar[i].y >= 0 && bar[i].y + bar[i].h <= c.h);
    CHECK(bar[i].y + bar[i].h == c.h);   // 画面の下の端に付く
    if (i + 1 < bar.size()) CHECK(bar[i].x + bar[i].w <= bar[i + 1].x);
  }
  printf("  ボタン（x,y,w,h）:");
  for (auto &r : bar) printf(" [%d,%d,%d,%d]", r.x, r.y, r.w, r.h);
  printf("\n");

  SECTION("行: 高さ 48px 以上・画面と下のボタンの内側・重ならない");
  int rowsBottomMax = 0;
  for (int count : {0, 1, 2, 3, 4, 5, 9})
    for (int firstSlot : {0, 1, 2})
      for (int top = 0; top <= std::max(0, count - 1); top++) {
        auto cs = cells(c, count, false, top, firstSlot);   // CoreS3 は固定の行が無い
        CHECK((int)cs.size() <= c.slots - firstSlot);
        for (auto &x : cs) {
          CHECK(x.r.h >= 48);
          CHECK(x.r.x >= 0 && x.r.x + x.r.w <= c.w && x.r.y >= c.rowsTop);
          CHECK(x.r.y + x.r.h + c.tapSlop < barTop);   // 当たりを広げても帯に届かない
          rowsBottomMax = std::max(rowsBottomMax, x.r.y + x.r.h);
        }
        for (size_t i = 0; i + 1 < cs.size(); i++) CHECK(cs[i].r.y + cs[i].r.h <= cs[i + 1].r.y);
      }
  printf("  行の下端の最大 %d、ボタンの上端 %d（間 %d px）\n", rowsBottomMax, barTop, barTop - rowsBottomMax);
  CHECK(barTop - rowsBottomMax >= 4);
  CHECK(c.slots == 3);

  SECTION("見出し・本文の帯と行");
  CHECK(c.titleY + 10 < 24);                 // 見出し（20px の字）は上の 24px に収まる
  CHECK(c.rowsTop >= 38);                    // 見出しの下の 1 行（y=30・16px の字）の下端 38 より下
  {
    int bodyLine3Bottom = 36 + 22 * 2 + 8;   // 本文 3 行（main.cpp の body: y = 36 + 22i・16px の字）
    CHECK(bodyLine3Bottom < slotY(c, 1));    // firstSlot = 1（確認の画面）の本文が行に被らない
    CHECK(36 + 22 * 4 + 8 < slotY(c, 2));    // firstSlot = 2（結果の画面）の本文は 5 行まで
    CHECK(textWidthAt(c, 30, 16) >= 300);    // 四角なので全幅
  }

  SECTION("タップの当たり: 帯と行は別の高さ・帯のボタンは近い方へ");
  for (size_t i = 0; i < bar.size(); i++) CHECK(barHit(c, bar[i].x + bar[i].w / 2, bar[i].y + bar[i].h / 2) == (int)i);
  CHECK(barHit(c, bar[0].x + bar[0].w + 1, barTop + 20) == 0 || barHit(c, bar[0].x + bar[0].w + 1, barTop + 20) == 1);
  CHECK(barHit(c, 160, barTop - c.barSlop) != -1);        // 帯の上の縁（広げた分）は当たる
  CHECK(barHit(c, 160, barTop - c.barSlop - 1) == -1);    // それより上は行の側
  CHECK(barHit(c, 160, c.h) == -1);                       // 画面の外
  // 行のどの点も、帯の当たりに入らない（行を押して帯が動くことは無い）
  for (int count : {1, 3, 9}) {
    auto cs = cells(c, count, false, 0, 0);
    for (auto &x : cs)
      for (int y = x.r.y - c.tapSlop; y < x.r.y + x.r.h + c.tapSlop; y++)
        for (int px = 0; px < c.w; px += 40) CHECK(barHit(c, px, y) == -1);
  }
  {
    auto cs = cells(c, 3, false, 0, 0);
    for (size_t k = 0; k < cs.size(); k++) CHECK(hitTest(c, cs, cs[k].r.x + cs[k].r.w / 2, cs[k].r.y + cs[k].r.h / 2) == (int)k);
    CHECK(hitTest(c, cs, 160, barTop + 10) == -1);        // 帯の中は行に当たらない
  }

  SECTION("フォーカス: 行 3 つ・固定の行なしで回る");
  {
    ListNav n;
    n.setup(5, false, c.slots);
    std::vector<bool> en(5, true);
    for (int i = 0; i < 5; i++) n.move(+1, en);
    CHECK(n.focus == 0 && n.top == 0);   // 端で回る
    n.move(-1, en);
    CHECK(n.focus == 4 && n.top == 2);
  }

  SECTION("StopWatch は帯なし（動きを変えていない）");
  CHECK(kStopWatch.barH == 0 && barRects(kStopWatch).empty() && barHit(kStopWatch, 233, 450) == -1);
  DONE();
}
