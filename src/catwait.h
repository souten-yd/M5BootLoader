// 目録の更新待ち（ControlDeck が GitHub から取り込んでいる間）の判断。純粋な関数だけ（host 試験 test/test_catwait.cpp）。
// ControlDeck の約束: GET /device/apps の返事に updating(bool)・retry_after(秒)・update{id,version}。updating が true の間は
// retry_after 秒ごとに同じ目録を取り直し、false になったらその目録を出す。古い ControlDeck は返さない（= updating なし）。
#pragma once
#include <stdint.h>

namespace catwait {
constexpr int kMinIntervalSec = 2;    // 取り直しの間隔の下限・上限（retry_after をこの範囲へ丸める）
constexpr int kMaxIntervalSec = 10;
constexpr int kDefaultIntervalSec = 3;   // retry_after が無い・0 以下のとき
constexpr uint32_t kMaxWaitMs = 120000;  // 待つのは最大 120 秒

inline int intervalSec(int retryAfter) {
  if (retryAfter <= 0) return kDefaultIntervalSec;
  return retryAfter < kMinIntervalSec ? kMinIntervalSec : (retryAfter > kMaxIntervalSec ? kMaxIntervalSec : retryAfter);
}

enum class Next {
  Show,      // 更新は終わった（updating が false）。取れた目録を出す
  Wait,      // まだ更新中。間隔を待って取り直す
  GiveUp,    // 120 秒を越えた。今ある目録を出す（知らせを添える）
  Failed,    // 取り直しの通信が失敗した。今ある目録を出して終える（知らせを添える）
  Cancelled, // 利用者がタッチ・ボタンでやめた。今ある目録を出す
};

// 取り直し（または最初の取得）の結果を見て、次にすることを決める。fetchOk = 通信と読み取りが成功した・elapsedMs = 待ち始めからの時間
inline Next next(bool fetchOk, bool updating, uint32_t elapsedMs, bool cancelled) {
  if (cancelled) return Next::Cancelled;
  if (!fetchOk) return Next::Failed;
  if (!updating) return Next::Show;
  return elapsedMs >= kMaxWaitMs ? Next::GiveUp : Next::Wait;
}
}  // namespace catwait
