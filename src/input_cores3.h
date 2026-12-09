// CoreS3 の入力の読み取り（機種ごとの層）。タッチだけ。電源ボタン（BtnPWR）と M5Unified の仮想ボタン（BtnA/B/C）は使わない。
// 画面の下の帯の 4 つのボタンが StopWatch のスイッチと同じ順序の操作になる（ui.h の barRects）:
//   前（Prev）・次（Next）: 押した瞬間に効き、押し続けると 0.5 秒後から 0.15 秒ごとに繰り返す
//   決定（Select）・戻る（Back）: 離したときに、指がそのボタンの上に残っていれば効く（指をずらせば取り消せる）
//   押している間 pressedBtn（0〜3）が立ち、描く側が色を変える
// リストの行: 押した場所で当て、離したときにタップ（1.2 秒未満・動き 24px 以内）。タップした行はその場で決定（main.cpp）。
//   縦に 24px を超えて動いたらなぞり。一覧を送る（40px で 1 行）。
//   動き出しが横ならホームのページを送る（Input::cols。oneShot のときは 1 回のなぞりで 1 ページだけ）。
// barOn = false の画面（ホーム）は帯が無い: 帯の当たりを取らず、下の端もふつうのタップになる。
// 消灯から起こした押下は操作にしない（離すまで握りつぶす）。減光中の押下は操作に使う（main.cpp の loop）。
#pragma once
#include <M5Unified.h>
#include "ui.h"
#include "touchstore.h"

namespace inputcores3 {

struct Reader {
  static constexpr uint32_t kTapMaxMs = 1200, kRepeatFirstMs = 500, kRepeatMs = 150;
  static constexpr int kTapMove = 24, kRowPx = 40, kColPx = 48;

  bool barOn = true;     // 下の帯を出している画面か（main.cpp が画面ごとに決める）
  bool oneShot = false;  // 1 回のなぞりで 1 つだけ送る（格子のページ）
  bool horiz = false, sent = false;
  int anchorX = 0;

  int pressedBtn = -1;   // 帯で押している最中のボタン（0〜3）。無ければ -1
  bool down = false, wake = false, scrolling = false;
  int bar = -1;          // 押し始めが帯のボタンなら 0〜3
  int x0 = 0, y0 = 0, anchorY = 0;
  uint32_t t0 = 0, lastRep = 0;
  bool repeated = false;

  // M5.update() の後に呼ぶ。anyHeld = 何かを押している（消灯・減光の判定に使う）
  ui::Input poll(uint32_t now, bool awake, bool &anyHeld) {
    ui::Input in;
    const ui::Board &B = ui::kCoreS3;
    auto t = M5.Touch.getDetail();   // 写し（座標に補正をかけるため）
    { int fx = t.x, fy = t.y; touchstore::fix(fx, fy, B.w, B.h); t.x = fx; t.y = fy; }
    anyHeld = t.isPressed();
    if (t.wasPressed()) {
      down = true; scrolling = false; repeated = false;
      x0 = t.x; y0 = t.y; t0 = now; lastRep = now; wake = !awake;
      bar = barOn ? ui::barHit(B, t.x, t.y) : -1;
      sent = false;
      pressedBtn = (bar >= 0 && !wake) ? bar : -1;
      if (pressedBtn == 0) in.a = ui::Action::Prev;
      else if (pressedBtn == 1) in.a = ui::Action::Next;
      return in;
    }
    if (down && t.isPressed()) {
      if (bar >= 0) {
        if (!wake && (bar == 0 || bar == 1)) {   // 前・次は押し続けると繰り返す
          uint32_t need = repeated ? kRepeatMs : kRepeatFirstMs;
          if (now - lastRep >= need) {
            lastRep = now;
            repeated = true;
            in.a = bar == 0 ? ui::Action::Prev : ui::Action::Next;
          }
        }
        return in;
      }
      if (!scrolling && !wake && (abs(t.x - x0) > kTapMove || abs(t.y - y0) > kTapMove)) {   // なぞりの始まり
        scrolling = true;
        horiz = ui::swipeHorizontal(t.x - x0, t.y - y0);
        anchorY = y0;
        anchorX = x0;
      }
      if (scrolling && oneShot && sent) return in;
      if (scrolling && horiz) {
        if (anchorX - t.x >= kColPx) { anchorX -= kColPx; in.a = ui::Action::Scroll; in.cols = +1; sent = true; }
        else if (t.x - anchorX >= kColPx) { anchorX += kColPx; in.a = ui::Action::Scroll; in.cols = -1; sent = true; }
      } else if (scrolling) {
        if (anchorY - t.y >= kRowPx) { anchorY -= kRowPx; in.a = ui::Action::Scroll; in.rows = +1; }
        else if (t.y - anchorY >= kRowPx) { anchorY += kRowPx; in.a = ui::Action::Scroll; in.rows = -1; }
        if (in.a == ui::Action::Scroll) sent = true;
      }
      return in;
    }
    if (down && t.wasReleased()) {
      down = false;
      int was = bar, wasPressed = pressedBtn;
      bool sc = scrolling, w = wake;
      pressedBtn = -1; bar = -1; scrolling = false;
      if (w || sc) return in;
      if (was >= 0) {
        if ((was == 2 || was == 3) && wasPressed == was && barOn && ui::barHit(B, t.x, t.y) == was)
          in.a = was == 2 ? ui::Action::Select : ui::Action::Back;
        return in;
      }
      if (now - t0 < kTapMaxMs && abs(t.x - x0) <= kTapMove && abs(t.y - y0) <= kTapMove) { in.a = ui::Action::Tap; in.x = x0; in.y = y0; }
      return in;
    }
    if (!t.isPressed() && down) { down = false; pressedBtn = -1; bar = -1; scrolling = false; }   // 取りこぼし（離しの事象が来なかった）
    return in;
  }
};

}  // namespace inputcores3
