// アプリを入れる前の「どこへ書くか・表をどう変えるか」を 1 か所で決める（純粋な計算。host 試験: test/test_instplan.cpp）。
// 決める順:
//   1. 中身の無い面（画像ではない区画）は、空きとして数える。新しい区画を作るとき、その面は表から外れて空きへ戻る。
//      （2026-12-08 CoreS3: 中身の無い ota_1（2.8MB）が表に残り、すき間しか空きに数えなかったので、入るはずのアプリが「入らない」になった）
//   2. それでも入らず、空きの合計は足りる（細切れ）なら、アプリを領域の先頭側へ詰め直す計画（compact.h・moves）を入れる。何も消さずに済む方が先。
//   3. 詰め直しでも入らなければ、SD に元がある別のアプリを、最後に使った順の古い方から空ける（applru.h）。
//   4. 場所が決まらなければ、何も書かない（Decision::writes() は空）。
// 書く範囲の安全（safe）: 書く範囲が、残す面（別のアプリ・同じアプリの古い面）や固定の区画に 1 バイトも重ならないこと。
//   重なってよいのは、その場で更新する自分の面・空きとして数えた中身の無い面・空けると決めた面だけ。書く直前に実機でも確かめる。
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "applru.h"
#include "compact.h"
#include "ptable.h"

namespace instplan {

struct Slot {
  uint32_t off = 0;      // 区画の開始位置
  bool valid = false;    // 画像が入っている（先頭が 0xE9 で、アプリの記述が読める）
  bool sameId = false;   // 入れようとしているアプリと同じ id
  uint64_t used = 0;     // 最後に使った順序（applru::Cand と同じ）
  bool backed = false;   // SD に元がある
};

struct Decision {
  ptable::Plan plan;                 // kind == Failed なら入らない（何も書かない）
  std::vector<uint32_t> reclaimed;   // 空きとして数えた、中身の無い面
  std::vector<uint32_t> victims;     // 空けると決めた面（SD に元がある・古い順）
  std::vector<compact::Move> moves;  // 先に行う詰め直し（空 = 詰め直さない）。plan は、動かした後の表に対する計画
  ptable::Layout afterMoves;         // moves を行った後の表（moves が空なら使わない）
  // 書く範囲（消して書く）。場所が決まらなければ空
  std::vector<ptable::Range> writes() const {
    std::vector<ptable::Range> w;
    if (plan.kind != ptable::Kind::Failed) w.push_back({plan.off, plan.size});
    return w;
  }
};

inline bool has(const std::vector<uint32_t> &v, uint32_t x) {
  for (uint32_t e : v)
    if (e == x) return true;
  return false;
}

// 中身の無い面を外した表（空きの計算・表示に使う）。oldOff（更新するアプリの今の面）は外さない
inline ptable::Layout reclaimEmpty(const ptable::Layout &cur, const std::vector<Slot> &slots, int64_t oldOff, std::vector<uint32_t> *reclaimed = nullptr) {
  ptable::Layout base = cur;
  for (auto &s : slots) {
    if (s.valid || (int64_t)s.off == oldOff) continue;
    bool inTable = false;
    for (auto &a : cur.apps) inTable |= a.offset == s.off;
    if (!inTable) continue;
    base = ptable::withoutApp(base, s.off);
    if (reclaimed) reclaimed->push_back(s.off);
  }
  return base;
}

// oldOff = そのアプリが今入っている面（無ければ -1）。allowEvict = SD に元があるアプリを空けてよい（SD のある機種）
// pct = 区画の余裕（既定 25%。自己更新の写しは一時の物なので 0）
inline Decision decide(const ptable::Layout &cur, const std::vector<Slot> &slots, int64_t oldOff, uint32_t binSize, bool allowEvict, int pct = ptable::kMarginPct) {
  Decision d;
  ptable::Layout base = reclaimEmpty(cur, slots, oldOff, &d.reclaimed);
  d.plan = ptable::planInstall(base, oldOff, binSize, pct);
  if (d.plan.kind == ptable::Kind::Failed && d.plan.fragmented) {   // 合計は足りるが連続でない: 詰め直せば入るか
    compact::CompactPlan cp = compact::planCompact(base, d.plan.need);
    if (cp.ok && !cp.moves.empty()) {
      ptable::Plan p = ptable::planInstall(cp.next, compact::mapOff(cp.moves, oldOff), binSize, pct);
      if (p.kind != ptable::Kind::Failed) {
        d.plan = p;
        d.moves = cp.moves;
        d.afterMoves = cp.next;
      }
    }
  }
  if (d.plan.kind == ptable::Kind::Failed && allowEvict) {   // 詰め直しでも入らなかったとき
    std::vector<applru::Cand> cands;
    for (auto &s : slots)
      if (s.valid && !s.sameId) cands.push_back({s.off, s.used, s.backed});
    std::vector<uint32_t> victims;
    if (applru::chooseVictims(base, oldOff, binSize, cands, victims, pct) && !victims.empty()) {
      ptable::Layout reduced = base;
      for (uint32_t v : victims) reduced = ptable::withoutApp(reduced, v);
      ptable::Plan p = ptable::planInstall(reduced, oldOff, binSize, pct);
      if (p.kind != ptable::Kind::Failed) {
        d.plan = p;
        d.victims = victims;
      }
    }
  }
  if (d.plan.kind == ptable::Kind::InPlace && d.moves.empty()) d.plan.next = cur;   // その場で更新するときは、表を書き換えない（中身の無い面もそのまま）
  return d;
}

// 書く範囲が安全か。安全でなければ why に理由
// 詰め直しがあるときは、移動の書く範囲（to〜to+size）を 1 つずつ、その時点の表に対して調べる（自分の旧区画との重なりは可。
// 固定の区画・領域の外・ほかの面とは重ならないこと）。入れるアプリの書く範囲は、動かした後の表に対して調べる。
inline bool safe(const ptable::Layout &cur, const Decision &d, std::string &why) {
  ptable::Layout run = cur;
  for (uint32_t r : d.reclaimed) run = ptable::withoutApp(run, r);
  for (auto &m : d.moves) {
    uint64_t w0 = m.to, w1 = (uint64_t)m.to + m.size;
    if (m.size == 0 || m.to >= m.from || m.to % ptable::kAlign || w0 < run.area.start || w1 > run.area.end) { why = "詰め直しの移動が正しくありません"; return false; }
    for (auto &f : run.fixed)
      if (f.offset < w1 && (uint64_t)f.offset + f.size > w0) { why = "詰め直しの書く範囲が固定の区画 " + ptable::nameOf(f) + " に重なります"; return false; }
    bool found = false;
    for (auto &a : run.apps) {
      if (a.offset == m.from) { found = a.size == m.size; continue; }   // 自分の旧区画
      if (a.offset < w1 && (uint64_t)a.offset + a.size > w0) {
        char b[96];
        snprintf(b, sizeof(b), "詰め直しの書く範囲が、残す面（0x%06X）に重なります", (unsigned)a.offset);
        why = b;
        return false;
      }
    }
    if (!found) { why = "詰め直しで移す区画が表にありません"; return false; }
    run = compact::withOffset(run, m.from, m.to);
  }
  for (auto &w : d.writes()) {
    uint64_t w0 = w.off, w1 = (uint64_t)w.off + w.size;
    if (w.size == 0 || w0 < cur.area.start || w1 > cur.area.end) { why = "書く範囲がアプリの領域の外です"; return false; }
    for (auto &f : run.fixed)
      if (f.offset < w1 && (uint64_t)f.offset + f.size > w0) { why = "書く範囲が固定の区画 " + ptable::nameOf(f) + " に重なります"; return false; }
    for (auto &a : run.apps) {
      if (!(a.offset < w1 && (uint64_t)a.offset + a.size > w0)) continue;
      bool own = d.plan.kind == ptable::Kind::InPlace && a.offset == w.off && a.size == w.size;
      if (own || has(d.victims, a.offset)) continue;
      char b[96];
      snprintf(b, sizeof(b), "書く範囲が、残す面（0x%06X）に重なります", (unsigned)a.offset);
      why = b;
      return false;
    }
  }
  return true;
}

}  // namespace instplan
