// M5OS の ELF アプリの実行（docs/os.md 2 章）。
// 起動の流れ: 一覧で選ぶ → request()（NVS に id と置き場を残して再起動）→ OS の setup() の最初で take() が要求を受け取り、
// 画面の部品や Wi-Fi を確保する前に run() する（アプリが使える内蔵 RAM をネイティブに近づける・状態をきれいにする）。
// アプリが戻る・launcher::back()・リセット → 再起動して OS の一覧へ（要求は take() で消えているので、落ちても繰り返さない）。
#pragma once
#include <Arduino.h>

namespace elfrun {

// Bump if the resident ELF marker, argc/argv contract or exported ABI becomes incompatible.
inline constexpr uint32_t residentAbiRevision = 1;

struct Req {
  char id[24] = {};
  uint8_t where = 0;   // appstore::Where
};

// 次の起動でアプリを実行する要求を残して再起動する
[[noreturn]] // 速い再起動（像の検査を飛ばす。elfrun.cpp）
[[noreturn]] void fastRestart();

void request(const char *id, uint8_t where);
// 起動の最初に 1 回呼ぶ。要求があれば out に入れて true（要求は消す）
bool take(Req &out);

struct Result {
  int rc = 0;
  String err;          // 空なら実行できた（rc はアプリの戻り値）
  uint32_t relocMs = 0, runMs = 0;
};
// buf（PSRAM・4 バイト境界・len バイト）の ELF を再配置して、専用のタスクで app_main(argc, argv) を呼ぶ。戻るまで待つ。
// buf は呼び出し側が返す（再配置の後は要らない）。stackBytes は内蔵 RAM に取る。0 なら呼んだタスクでそのまま動かす
Result run(const uint8_t *buf, size_t len, const char *id, const char *board, uint32_t stackBytes = 24 * 1024);

struct Returned {
  Result loader;
  bool returned = false;
  int appCode = 0;
};
// Only in caller task; no launcher bookkeeping, storage, or restart.
Returned runReturning(const uint8_t *buf, size_t len, const char *id, const char *board);

// いま ELF アプリを実行中か（記号の差し替えの関数が見る）
bool appRunning();

}  // namespace elfrun
