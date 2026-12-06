// 面が足りないときに空ける区画の選び方（src/applru.h）の試験。
// 目的: SD に元があるアプリだけを、最後に使った順の古い方から、入る所まで最小限だけ空けること。SD に元が無いアプリは動かさないこと。
// 根拠: 仕様（2026-12-06）「面が足りなければ最後に使った時刻が古いアプリ（SD に元がある）から空ける」。
#include "../src/applru.h"
#include "check.h"

using namespace ptable;
static const uint32_t MB = 1024 * 1024;

static Layout mk(std::vector<std::pair<uint32_t, uint32_t>> parts) {   // {offset, size}
  Layout l;
  l.area = {0x2D0000, 0xFF0000};
  for (auto &p : parts) {
    Entry e;
    e.type = T_APP;
    e.offset = p.first;
    e.size = p.second;
    l.apps.push_back(e);
  }
  renumber(l);
  return l;
}

int main() {
  // 領域 0x2D0000〜0xFF0000（約 13.1MB）を 4 つの区画（3MB ずつ）で埋める。残りは約 1.1MB
  const uint32_t A = 0x2D0000, S = 3 * MB;
  Layout l = mk({{A, S}, {A + S, S}, {A + 2 * S, S}, {A + 3 * S, S}});
  std::vector<uint32_t> v;

  SECTION("入るなら空けない");
  CHECK(applru::chooseVictims(l, -1, 500 * 1024, {}, v) && v.empty());

  SECTION("一番古い（used が小さい）SD 元ありを空ける");
  std::vector<applru::Cand> c = {{A, 5, true}, {A + S, 2, true}, {A + 2 * S, 9, true}, {A + 3 * S, 7, true}};
  CHECK(applru::chooseVictims(l, -1, 2 * MB, c, v));
  CHECK(v.size() == 1 && v[0] == A + S);

  SECTION("SD に元が無いものは、一番古くても動かさない");
  c[1].backed = false;
  CHECK(applru::chooseVictims(l, -1, 2 * MB, c, v));
  CHECK(v.size() == 1 && v[0] == A);   // 次に古い（used=5）

  SECTION("1 つで足りなければ 2 つ空ける（隣り合わないと連続の空きにならないので、足りる組み合わせまで進む）");
  c = {{A, 1, true}, {A + S, 5, true}, {A + 2 * S, 2, true}, {A + 3 * S, 9, true}};
  CHECK(applru::chooseVictims(l, -1, 4 * MB, c, v));
  CHECK(!v.empty());
  Layout t = l;
  for (uint32_t o : v) t = withoutApp(t, o);
  CHECK(planInstall(t, -1, 4 * MB).kind != Kind::Failed);

  SECTION("無駄に空けない（大きい区画 1 つで足りるなら、先に選んだ小さい区画は残す）");
  Layout l2 = mk({{A, 1 * MB}, {A + 1 * MB, 8 * MB}, {A + 9 * MB, 3 * MB}});   // 後ろの余りは 約 1.1MB
  std::vector<applru::Cand> c2 = {{A, 1, true}, {A + 1 * MB, 2, true}, {A + 9 * MB, 3, true}};
  CHECK(applru::chooseVictims(l2, -1, 6 * MB, c2, v));
  CHECK(v.size() == 1 && v[0] == A + 1 * MB);

  SECTION("全部空けても入らなければ false");
  CHECK(!applru::chooseVictims(l, -1, 20 * MB, c, v) && v.empty());

  SECTION("更新する自分の今の区画は空ける対象にしない");
  c = {{A, 1, true}, {A + S, 2, true}, {A + 2 * S, 3, true}, {A + 3 * S, 4, true}};
  CHECK(applru::chooseVictims(l, (int64_t)A, 4 * MB, c, v));
  for (uint32_t o : v) CHECK(o != A);

  SECTION("元が SD に無い物ばかりなら空けられない");
  for (auto &x : c) x.backed = false;
  CHECK(!applru::chooseVictims(l, -1, 2 * MB, c, v));
  DONE();
}
