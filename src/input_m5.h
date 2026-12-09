// StopWatch の入力の読み取り（機種ごとの層）。M5Unified の BtnA（黄）・BtnB（青）とタッチを、ui.h の抽象の入力へ変える。
// BtnPWR は電源用なので使わない。CoreS3 へ移すときは、これと同じ形（poll が ui::Input を返す）の別ファイルを足す
// （CoreS3 は電源ボタンとタッチだけ。次・前・決定・戻るはタッチの帯などで作る）。
//   黄の短押し=次 / 長押し(0.6 秒・離す前に効く・押しっぱなしで繰り返す)=前 / 青の短押し=決定 / 青の長押し=戻る
//   タップ: 押した場所で当て、離したときに確定。1.2 秒未満・動きが 48px 以内なら、少し動いても長めでもタップ。
//   48px を超えて動いたら、なぞり。動き出しが縦なら一覧を送り（64px で 1 行・Input::rows）、横ならホームのアイコンを送る
//   （64px で 1 つ・Input::cols）。消灯から起こした押下は操作にしない。
#pragma once
#include <M5Unified.h>
#include "ui.h"
#include "touchstore.h"

namespace inputm5 {

struct Reader {
  ui::ButtonMachine a, b;
  bool tDown = false, tWake = false, scrolling = false, horiz = false;
  int tx0 = 0, ty0 = 0, anchorY = 0, anchorX = 0;
  uint32_t tT0 = 0;
  static constexpr uint32_t kTapMaxMs = 1200;
  static constexpr int kTapMove = 48, kRowPx = 64, kColPx = 64;

  Reader() { b.repeatMs = 0; }

  // M5.update() の後に呼ぶ。anyHeld = 何かを押している（消灯・減光の判定に使う）
  ui::Input poll(uint32_t now, bool awake, bool &anyHeld) {
    ui::Input in;
    auto t = M5.Touch.getDetail();   // 写し（座標に補正をかけるため）
    { int fx = t.x, fy = t.y; touchstore::fix(fx, fy, ui::kStopWatch.w, ui::kStopWatch.h); t.x = fx; t.y = fy; }
    ui::BtnEv ea = a.update(now, M5.BtnA.isPressed());
    ui::BtnEv eb = b.update(now, M5.BtnB.isPressed());
    if (!awake) { a.swallowCurrent(); b.swallowCurrent(); }
    anyHeld = M5.BtnA.isPressed() || M5.BtnB.isPressed() || t.isPressed();
    if (ea == ui::BtnEv::Short) in.a = ui::Action::Next;
    else if (ea == ui::BtnEv::Long || ea == ui::BtnEv::Repeat) in.a = ui::Action::Prev;
    else if (eb == ui::BtnEv::Short) in.a = ui::Action::Select;
    else if (eb == ui::BtnEv::Long) in.a = ui::Action::Back;
    if (in.a != ui::Action::None) return in;
    if (t.wasPressed()) { tDown = true; scrolling = false; tx0 = t.x; ty0 = t.y; tT0 = now; tWake = !awake; }
    if (tDown && t.isPressed() && (abs(t.x - tx0) > kTapMove || abs(t.y - ty0) > kTapMove)) {   // なぞり
      tDown = false;
      scrolling = !tWake;
      horiz = ui::swipeHorizontal(t.x - tx0, t.y - ty0);
      anchorY = ty0;
      anchorX = tx0;
    }
    if (scrolling && horiz && t.isPressed()) {
      if (anchorX - t.x >= kColPx) { anchorX -= kColPx; in.a = ui::Action::Scroll; in.cols = +1; }
      else if (t.x - anchorX >= kColPx) { anchorX += kColPx; in.a = ui::Action::Scroll; in.cols = -1; }
    } else if (scrolling && t.isPressed()) {
      if (anchorY - t.y >= kRowPx) { anchorY -= kRowPx; in.a = ui::Action::Scroll; in.rows = +1; }
      else if (t.y - anchorY >= kRowPx) { anchorY += kRowPx; in.a = ui::Action::Scroll; in.rows = -1; }
    }
    if (t.wasReleased()) {
      scrolling = false;
      if (tDown) {
        tDown = false;
        if (now - tT0 < kTapMaxMs && !tWake) { in.a = ui::Action::Tap; in.x = tx0; in.y = ty0; }
      }
    }
    return in;
  }
};

}  // namespace inputm5
