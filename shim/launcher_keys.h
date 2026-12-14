// 設定の画面を開く物理ボタン（M5OS の全アプリ共通。決まりは AGENTS.md 3 章）。
//   CoreS3:    電源ボタンの短押し（M5.BtnPWR.wasClicked。長押しの電源断は PMIC のまま）
//   StopWatch: 2 つのキー（BtnA・BtnB）を同時に 0.8 秒押し続ける
// 使い方: loop() で M5.update() の後に毎回 1 回だけ launcher::settingsKey() を呼び、true のコマで設定の画面を開く（開いていれば閉じる）。
//   2 つのキーを同時に押している間は launcher::settingsKeysHeld() が true。単独のキーの操作（離したときに動く物など）はその間止める。
// 遊びの最中（潜水など）は、遊びを止めてから開く（閉じたら続きから）。
// 仮想のボタンとタップ（USB の試しの命令から押す。本物の押しと同じ道を通す）:
//   loop() の頭で M5.update() の代わりに launcher::update() を呼ぶ。押している間は、本物の状態を上書きする。
//   launcher::vkeyPress(1=A|2=B|4=PWR, ms) で ms 押して離す。launcher::vtap(x, y) で 1 回タップ（アプリのタッチの読みが launcher::vtapTake を見る）。
#pragma once
#include <M5Unified.h>

namespace launcher {

constexpr uint32_t kSettingsHoldMs = 800;   // StopWatch の 2 キーの長押し

inline bool settingsKeysHeld() {
  return M5.getBoard() != m5::board_t::board_M5StackCoreS3 && M5.BtnA.isPressed() && M5.BtnB.isPressed();
}

inline bool settingsKey() {
  if (M5.getBoard() == m5::board_t::board_M5StackCoreS3) return M5.BtnPWR.wasClicked();
  static uint32_t since = 0;
  static bool fired = false;
  if (!settingsKeysHeld()) { since = 0; fired = false; return false; }
  const uint32_t now = millis();
  if (!since) since = now ? now : 1;
  if (!fired && now - since >= kSettingsHoldMs) { fired = true; return true; }
  return false;
}

namespace vk {
struct Key { uint32_t until = 0, dur = 0; bool on = false, started = false; };   // dur は最初に当てたコマから数える（命令の後に loop が止まっても押す長さが縮まない）
inline Key a, b, pwr;
inline int tapX = -1, tapY = -1;
}  // namespace vk

inline void vkeyPress(uint8_t mask, uint32_t ms) {
  const vk::Key k{0, ms ? ms : 1, true, false};
  if (mask & 1) vk::a = k;
  if (mask & 2) vk::b = k;
  if (mask & 4) vk::pwr = k;
}
inline void vtap(int x, int y) { vk::tapX = x; vk::tapY = y; }
inline bool vtapTake(int& x, int& y) {
  if (vk::tapX < 0) return false;
  x = vk::tapX; y = vk::tapY; vk::tapX = vk::tapY = -1; return true;
}

// M5.update() の代わり。仮想のキーを押している間は、本物の読みの前の状態へ戻してから仮想の押しを与える（同じコマで押す・離すが二重に出ない）
inline void update() {
  const m5::Button_Class sa = M5.BtnA, sb = M5.BtnB, sp = M5.BtnPWR;
  M5.update();
  const uint32_t now = millis();
  auto apply = [now](m5::Button_Class& btn, const m5::Button_Class& saved, vk::Key& k) {
    if (!k.on) return;
    btn = saved;
    if (!k.started) { k.started = true; k.until = now + k.dur; }
    const bool press = int32_t(k.until - now) > 0;
    btn.setRawState(now, press);
    if (!press && int32_t(now - k.until) >= 60) k.on = false;   // 離しも 60ms 与え続ける（揺れ止めの間の 1 回だけでは離しが入らず、押したままに残った。2026-12-13 CoreS3 の電源）
  };
  apply(M5.BtnA, sa, vk::a);
  apply(M5.BtnB, sb, vk::b);
  apply(M5.BtnPWR, sp, vk::pwr);
}

}  // namespace launcher
