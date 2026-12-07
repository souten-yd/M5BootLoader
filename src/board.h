// 機種ごとの設定（画面の形・アプリを置ける範囲・入力の方式）を 1 か所に集める。機種は -DBOARD_xxx で選ぶ（platformio.ini の env）。
// 区画表の部品 ptable.h・リストの配置 ui.h は機種に依らない。機種ごとの入力の読み取りは input_m5.h（StopWatch）・input_cores3.h（CoreS3）。
#pragma once
#include "ptable.h"
#include "ui.h"

namespace board {
#if defined(BOARD_CORES3)
constexpr const ui::Board &kScreen = ui::kCoreS3;
// CoreS3: launcher（factory）は 0x10000〜0x2D0000（partitions/launcher_cores3.csv）。その後ろから coredump の手前までがアプリの領域。
// nvs 0x9000・otadata 0xe000・coredump 0xff0000 は固定（各アプリの設定が NVS にある。位置と中身は変えない）
constexpr ptable::Area kArea = {0x2D0000, 0xFF0000};
constexpr bool kHasButtons = false;   // 物理のスイッチは電源ボタンだけ（長押しで電源が切れるので使わない）
constexpr bool kHasBar = true;        // 画面の下の 4 つのタッチボタン（前・次・決定・戻る）
constexpr bool kHasSd = true;         // マイクロ SD（画面と同じ SPI バス）
constexpr bool kHasPinnedRow = false; // 固定の「戻る」の行は無い（帯の戻る）
constexpr bool kHasClockFace = false; // 待ち受けの時計は無い（最初の画面がホーム。時刻と電池は上の帯）
constexpr bool kHasHaptic = false;    // 振動は無い
constexpr bool kStripRender = true;   // 画面は内蔵 RAM の帯 1 本に、帯ごとに描いて送る（PSRAM の全画面のスプライトは書くだけで遅い。main.cpp の paint）
constexpr bool kWarnNoShim = true;    // shim（launcher_shim.h）を持たないアプリは、ランチャーへ戻れない。起動の前に知らせる
constexpr bool kMigrateV1 = false;    // v1 の表の移し替えは StopWatch だけ（CoreS3 の表は PC の道具が最初から詰めて作る）
constexpr bool kSeedIds = true;       // PC の道具（cores3_install.py）が区画の末尾に残した名乗りを、最初の起動で台帳へ写す
#else
constexpr const ui::Board &kScreen = ui::kStopWatch;
// StopWatch: 工場の面（launcher 0x20000〜0x2E0000）の次から coredump の手前まで。storage（spiffs）は使われていないのでここに含める
constexpr ptable::Area kArea = {0x2E0000, 0xFF0000};
constexpr bool kHasButtons = true;
constexpr bool kHasBar = false;
constexpr bool kHasSd = false;
constexpr bool kHasPinnedRow = true;
constexpr bool kHasClockFace = true;  // 待ち受けは時計。そこからホーム（カルーセル）へ
constexpr bool kHasHaptic = true;     // 決定のとき短く振動する（M5.Power.setVibration。無い個体では何もしない）
constexpr bool kStripRender = false;  // 画面は PSRAM の全画面のスプライトに描き、変わった所だけ描き直して送る（466×466 は内蔵 RAM の帯では回数が多い。実測してから決める）
constexpr bool kWarnNoShim = false;
constexpr bool kSeedIds = false;
constexpr bool kMigrateV1 = true;
#endif
}  // namespace board
