// Wi-Fi の接続先（プライマリ・セカンダリ）を、どの順に試すかを決める純粋な部分（Arduino に依らない。host 試験できる）。
// 規則（ランチャーの src/ctl.cpp と、アプリの shim の launcher_assets.h で同じ）:
//   1. 予備（ssid2）が無い → プライマリだけ。スキャンもしない（今までの動きのまま）。
//   2. 予備がある → スキャンで見えた SSID を調べ、
//        プライマリだけ見える / 両方見える … プライマリ → （見えていれば）セカンダリ
//        セカンダリだけ見える         … セカンダリだけ
//        どちらも見えない（隠し SSID・スキャン失敗）… プライマリ → セカンダリ
//      「見えない」ほうは、もう片方が見えているときは試さない（時間の無駄）。
// 呼び出し側は、予備があるときだけ WiFi.scanNetworks() をして見えたかを渡し、終わったら WiFi.scanDelete() を呼ぶ。
#pragma once

namespace launcher {
namespace wifi {

enum Which { Primary = 0, Secondary = 1 };

struct Order {
  int n = 0;
  int idx[2] = {Primary, Primary};
};

// hasSecondary: ssid2 が空でないか。pVis / sVis: スキャンで見えたか（スキャンしていない・失敗は false）
inline Order order(bool hasSecondary, bool pVis, bool sVis) {
  Order o;
  if (!hasSecondary) { o.idx[o.n++] = Primary; return o; }
  if (sVis && !pVis) { o.idx[o.n++] = Secondary; return o; }
  o.idx[o.n++] = Primary;
  if (sVis || !pVis) o.idx[o.n++] = Secondary;   // 両方見える／どちらも見えない → 続けてセカンダリ。プライマリだけ見えるときは足さない
  return o;
}

// 順に試し、最初に成功した接続先（Which）を返す。全部失敗なら -1。tryOne(Which) は 1 回の接続の試行（成功で true）
template <class F>
inline int connectInOrder(const Order &o, F tryOne) {
  for (int i = 0; i < o.n; i++) if (tryOne(o.idx[i])) return o.idx[i];
  return -1;
}

}  // namespace wifi
}  // namespace launcher
