// 面が足りないときの「どれを空けるか」（LRU）。純粋な計算（host 試験: test/test_applru.cpp）。
// 空けてよいのは、SD に元がある（消しても SD から戻せる）アプリの区画だけ。最後に使った順が古いものから 1 つずつ空け、入るようになった所で止める。
// SD に元が無いアプリ（ソースの無いコンパニオンなど）は、どれだけ古くても動かさない。
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "ptable.h"

namespace applru {

struct Cand {
  uint32_t off = 0;     // 区画の開始位置
  uint64_t used = 0;    // 最後に使った順序（大きいほど新しい。0 = 記録なし＝一番古い扱い）
  bool backed = false;  // SD に元がある
};

// binSize の像を入れるために空ける区画（古い順）を victims に入れる。
// 返り値: true = 空ける必要なし（victims は空）または空ければ入る / false = 空けても入らない（victims は空）
// oldOff: 更新するアプリの今の区画（planInstall が自分で外すので、空ける対象にしない。無ければ -1）
inline bool chooseVictims(const ptable::Layout &l, int64_t oldOff, uint32_t binSize, std::vector<Cand> cands, std::vector<uint32_t> &victims, int pct = ptable::kMarginPct) {
  victims.clear();
  if (ptable::planInstall(l, oldOff, binSize, pct).kind != ptable::Kind::Failed) return true;
  cands.erase(std::remove_if(cands.begin(), cands.end(), [&](const Cand &c) { return !c.backed || (int64_t)c.off == oldOff; }), cands.end());
  std::stable_sort(cands.begin(), cands.end(), [](const Cand &a, const Cand &b) { return a.used < b.used; });
  ptable::Layout cur = l;
  std::vector<uint32_t> picked;
  for (auto &c : cands) {
    cur = ptable::withoutApp(cur, c.off);
    picked.push_back(c.off);
    if (ptable::planInstall(cur, oldOff, binSize, pct).kind != ptable::Kind::Failed) {
      // 無駄に空けない: 後から選んだものを戻しても入るなら戻す（大きい区画 1 つで足りたとき、先に空けた小さい区画を残す）
      for (size_t i = 0; i + 1 < picked.size();) {
        ptable::Layout t = l;
        for (size_t k = 0; k < picked.size(); k++)
          if (k != i) t = ptable::withoutApp(t, picked[k]);
        if (ptable::planInstall(t, oldOff, binSize, pct).kind != ptable::Kind::Failed) picked.erase(picked.begin() + i);
        else i++;
      }
      victims = picked;
      return true;
    }
  }
  return false;
}

}  // namespace applru
