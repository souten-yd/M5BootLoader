// 素材を読む道の順を決める純粋な関数（Arduino に依らない。host 試験できる）。
// 規則: SD があれば SD → ストリーミング（net のとき）→ 本体（埋め込み。必ず最後）。SD の無い機種（StopWatch）はストリーミング → 本体。
#pragma once
#include <cstdint>

namespace launcher {

enum class Route : uint8_t { Sd = 0, Http = 1, Builtin = 2 };

struct Plan {
  Route r[3] = {Route::Builtin, Route::Builtin, Route::Builtin};
  int n = 0;
};

// boardHasSd: 機種に SD の口があるか（StopWatch は無い）。sd: ランチャーが起動の時点で SD を読めたか。net: Wi-Fi・ControlDeck の住所・鍵がそろっているか
inline Plan plan(bool boardHasSd, bool sd, bool net) {
  Plan p;
  if (boardHasSd && sd) p.r[p.n++] = Route::Sd;
  if (net) p.r[p.n++] = Route::Http;
  p.r[p.n++] = Route::Builtin;
  return p;
}

}  // namespace launcher
