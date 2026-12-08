// 目録の更新待ちの判断（src/catwait.h）の試験。
// 目的: retry_after が 2〜10 秒に丸まること・updating が false になれば出すこと・120 秒で諦めること・取り直しの失敗とやめる操作で終わること。
// 根拠: 2026-12-09 利用者の要望。ControlDeck が目録の呼び出しで GitHub から取り込む間、ランチャーは待つ画面を出し、終わりしだい新しい目録を出す。
//   待ちが終わらない・間隔が短すぎて ControlDeck を叩き続ける・失敗で固まる、を防ぐ。
#include "../src/catwait.h"
#include "check.h"

using namespace catwait;

int main() {
  SECTION("間隔の丸め");
  CHECK(intervalSec(0) == 3 && intervalSec(-5) == 3);   // 無い
  CHECK(intervalSec(1) == 2 && intervalSec(2) == 2);
  CHECK(intervalSec(5) == 5 && intervalSec(10) == 10);
  CHECK(intervalSec(11) == 10 && intervalSec(600) == 10);

  SECTION("次にすること");
  CHECK(next(true, false, 0, false) == Next::Show);          // 最初から更新なし（古い ControlDeck も同じ）
  CHECK(next(true, true, 0, false) == Next::Wait);
  CHECK(next(true, true, 119999, false) == Next::Wait);
  CHECK(next(true, true, 120000, false) == Next::GiveUp);    // 上限
  CHECK(next(true, true, 500000, false) == Next::GiveUp);
  CHECK(next(true, false, 60000, false) == Next::Show);      // 待った後に終わった
  CHECK(next(true, false, 130000, false) == Next::Show);     // 終わっていれば上限を越えても目録を出す
  CHECK(next(false, false, 5000, false) == Next::Failed);    // 取り直しの失敗
  CHECK(next(false, true, 5000, false) == Next::Failed);
  CHECK(next(true, true, 5000, true) == Next::Cancelled);    // 操作でやめる（失敗より優先）
  CHECK(next(false, false, 5000, true) == Next::Cancelled);
  DONE();
}
