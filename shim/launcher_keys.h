// 設定の画面を開く物理ボタン（M5OS の全アプリ共通。決まりは AGENTS.md 3 章）。
//   CoreS3:    電源ボタンの短押し（M5.BtnPWR.wasClicked。長押しの電源断は PMIC のまま）
//   StopWatch: 2 つのキー（BtnA・BtnB）を同時に 0.8 秒押し続ける
// 使い方: loop() で M5.update() の後に毎回 1 回だけ launcher::settingsKey() を呼び、true のコマで設定の画面を開く（開いていれば閉じる）。
//   2 つのキーを同時に押している間は launcher::settingsKeysHeld() が true。単独のキーの操作（離したときに動く物など）はその間止める。
// アプリの中で遊びを止めずに開けない場面（潜水の最中など）は、開かずに無視してよい（その場面で開けないことは画面か説明書に書く）。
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

}  // namespace launcher
