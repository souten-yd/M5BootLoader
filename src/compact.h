// アプリの区画の詰め直し（コンパクション）。純粋な部品（host 試験: test/test_compact.cpp）。設計: docs/design.md 13.3。
// 目的: 空きの合計は足りるのに細切れで入らないとき、アプリを領域の先頭側へ順に寄せて、連続した空きを作る。
//   計画（planCompact）: offset の小さい順に、各アプリを「直前の空きの先頭」へ下げる。区画の大きさは変えず、上へは動かさない。
//     必要な連続の空きができた時点で止める（余分に動かさない）。名前・番号（ota_N）の順は変わらない。
//   実行（runMove / resume）: 1 つずつ。電源が切れても、記録 cmv から続けられる（selfupd.h と同じ作り）。
//     1. otadata を消す（次の起動は必ずランチャー。移しかけのアプリが起動されない）
//     2. 記録 cmv（from・to・size・画像の長さ len・画像の sha256・済んだバイト数 done）を、書く前に残す
//     3. 4KB ずつ from → to へ写す（読む → to を消す → 書く → 読み戻して一致）。to < from で 64KB 境界なので、書く位置は
//        まだ読んでいない元の範囲に届かない（届くのは既に写した部分だけ）。done は 64KB ごとに記録する
//     4. to の先頭 len バイトの sha256 を記録と照合 → 5. 表の from を to に変えて書く → 6. 台帳を写す（冪等）→ 7. 記録を消す
//   続き: 記録があれば、表でそのアプリが from にあるか to にあるかで段を決める（from = 3 の続き、to = 6 から、どちらも無い = 記録を消す）。
// 機器に触れる部分は Env（read / erase / write / sha / 表 / 記録 / 台帳 / otadata / 進み具合）として渡す。実機は main.cpp、試験は偽の Env。
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "ptable.h"

namespace compact {

using ptable::Layout;
using ptable::Entry;

constexpr uint32_t kStep = ptable::kAlign;   // 記録する単位（64KB）
constexpr uint32_t kSub = 4096;              // 1 回に読み書きする単位（フラッシュの消去単位）
constexpr uint32_t kNone = 0xFFFFFFFFu;

struct Move { uint32_t from = 0, to = 0, size = 0; };

struct CompactPlan {
  bool ok = false;             // true: moves（空でもよい）の後で need の連続の空きができる
  std::vector<Move> moves;
  Layout next;                 // 動かした後の表
  uint32_t bytes() const { uint32_t t = 0; for (auto &m : moves) t += m.size; return t; }
};

inline const Entry *appAt(const Layout &l, uint32_t off) {
  for (auto &a : l.apps)
    if (a.offset == off) return &a;
  return nullptr;
}

inline int64_t mapOff(const std::vector<Move> &mv, int64_t off) {
  for (auto &m : mv)
    if ((int64_t)m.from == off) return m.to;
  return off;
}

// 連続した need バイトの空きを作る。動かさずに足りるなら moves は空で ok。合計が足りない（または固定の区画が邪魔）なら ok = false
inline CompactPlan planCompact(const Layout &l, uint32_t need) {
  CompactPlan p;
  p.next = l;
  if (ptable::largestFree(l) >= need) { p.ok = true; return p; }
  if (ptable::totalFree(l) < need) return p;
  struct Item { Entry e; bool app; };
  std::vector<Item> items;
  for (auto &e : l.fixed) items.push_back({e, false});
  for (auto &e : l.apps) items.push_back({e, true});
  std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.e.offset < b.e.offset; });
  uint32_t cur = l.area.start;   // 今の「空きの先頭」（ここより下は詰め終えた）
  for (auto &it : items) {
    uint64_t end = (uint64_t)it.e.offset + it.e.size;
    if (end <= l.area.start || it.e.offset >= l.area.end) continue;
    if (!it.app) {   // 固定の区画は動かさない。その後ろから詰める
      cur = std::max<uint32_t>(cur, ptable::roundUp((uint32_t)std::min<uint64_t>(end, l.area.end), ptable::kAlign));
      continue;
    }
    if (it.e.offset > cur) {
      p.moves.push_back({it.e.offset, cur, it.e.size});
      for (auto &a : p.next.apps)
        if (a.offset == it.e.offset) a.offset = cur;
      ptable::renumber(p.next);
      cur += it.e.size;
      if (ptable::largestFree(p.next) >= need) { p.ok = true; return p; }
    } else {
      cur = std::max<uint32_t>(cur, (uint32_t)end);
    }
  }
  p.moves.clear();
  p.next = l;
  p.ok = false;
  return p;
}

// ---------------------------------------------------------------- 記録（NVS cdlaunch の "cmv"）
struct Rec {
  uint32_t from = 0, to = 0, size = 0;   // 移す区画（大きさは変えない）
  uint32_t len = 0;                      // 画像の長さ（写すのは 64KB へ切り上げた分）
  uint32_t done = 0;                     // 写し終えたバイト数（64KB の倍数）
  std::string sha;                       // 写す前に from を読んで数えた、先頭 len バイトの sha256（64 桁の 16 進）
};

inline std::string encode(const Rec &r) {
  char b[96];
  snprintf(b, sizeof(b), "1|%x|%x|%x|%x|%x|", (unsigned)r.from, (unsigned)r.to, (unsigned)r.size, (unsigned)r.len, (unsigned)r.done);
  return std::string(b) + r.sha;
}

inline bool decode(const std::string &s, Rec &r) {
  r = Rec();
  std::string f[7];
  size_t n = 0, p = 0;
  while (n < 7) {
    size_t q = s.find('|', p);
    if (q == std::string::npos) { f[n++] = s.substr(p); break; }
    f[n++] = s.substr(p, q - p);
    p = q + 1;
  }
  if (n != 7 || f[0] != "1") return false;
  unsigned long v[5];
  for (int i = 0; i < 5; i++) {
    const std::string &x = f[i + 1];
    if (x.empty() || x.size() > 8) return false;
    char *e = nullptr;
    v[i] = strtoul(x.c_str(), &e, 16);
    if (!e || *e) return false;
  }
  if (f[6].size() != 64) return false;
  for (char c : f[6])
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  r.from = (uint32_t)v[0]; r.to = (uint32_t)v[1]; r.size = (uint32_t)v[2]; r.len = (uint32_t)v[3]; r.done = (uint32_t)v[4];
  r.sha = f[6];
  if (r.from % ptable::kAlign || r.to % ptable::kAlign || r.size % ptable::kAlign || r.size == 0 || r.to >= r.from) return false;
  if (r.len == 0 || r.len > r.size || r.done % kStep || r.done > ptable::roundUp(r.len, kStep)) return false;
  return true;
}

// ---------------------------------------------------------------- 台帳を写す
// 台帳の鍵は store.h（partKey p・shaKey h・useKey u・offKey O_・lastoff）と main.cpp の confirmKey（w）と同じ形。
// 途中で切れても、もう一度呼べば同じ結果になる（旧キーは最後の p を消すまで残る。O_ の id は p<from> から引くので p を最後に動かす）。
//   L: bool getS(key, std::string&) / bool hasK(key) / uint32_t getU(key, def) / void putU(key, v) / void moveKey(from, to)（型ごと写して旧を消す）
inline std::string keyOf(char c, uint32_t off) { char b[16]; snprintf(b, sizeof(b), "%c%x", c, (unsigned)off); return b; }

template <class L>
void moveLedger(L &g, uint32_t from, uint32_t to) {
  std::string pv;
  if (g.getS(keyOf('p', from), pv) && !pv.empty()) {
    std::string id = pv.substr(0, pv.find('|'));
    if (!id.empty()) {
      std::string ok = ("O_" + id).substr(0, 15);
      if (g.hasK(ok) && g.getU(ok, kNone) == from) g.putU(ok, to);
    }
  }
  if (g.hasK("lastoff") && g.getU("lastoff", kNone) == from) g.putU("lastoff", to);
  for (char c : {'h', 'u', 'w'})
    if (g.hasK(keyOf(c, from))) g.moveKey(keyOf(c, from), keyOf(c, to));
  if (g.hasK(keyOf('p', from))) g.moveKey(keyOf('p', from), keyOf('p', to));
}

// ---------------------------------------------------------------- 実行
// Env:
//   bool read(off, uint8_t*, n) / bool erase(off, n) / bool write(off, const uint8_t*, n)   生のフラッシュ
//   std::string sha(off, len)             先頭 len バイトの sha256（読めなければ空）
//   uint32_t imageLen(off, size)          その区画の画像の長さ（画像でなければ 0）
//   bool readLayout(Layout&) / bool writeLayout(const Layout&)   今の表を読む・（検査して）書く。書いたら読み戻して一致を確かめる
//   void eraseOtadata()
//   bool saveRec(const Rec&) / bool loadRec(Rec&) / void clearRec()
//   void moveLedger(from, to)             台帳を写す（compact::moveLedger を呼ぶ）
//   void progress(uint32_t doneBytes, uint32_t totalBytes)  1 つの移動の中の進み具合（64KB ごと）
//   void log(const char*)
inline Layout withOffset(const Layout &l, uint32_t from, uint32_t to) {
  Layout r = l;
  for (auto &a : r.apps)
    if (a.offset == from) a.offset = to;
  ptable::renumber(r);
  return r;
}

// 移す前の検査: そのアプリが from にあり、to へ動かした表が重ならない（固定・ほかの面・領域の外）こと
inline bool movable(const Layout &l, const Move &m, std::string &why) {
  const Entry *a = appAt(l, m.from);
  if (!a || a->size != m.size) { why = "移す区画が表にありません"; return false; }
  if (m.to >= m.from || m.to % ptable::kAlign || m.from % ptable::kAlign) { why = "移す先が正しくありません"; return false; }
  return ptable::check(withOffset(l, m.from, m.to), why);
}

// done から最後まで写す。写すのは画像の長さを 64KB へ切り上げた分（区画の残りは写さない）。成功で true
template <class E>
bool copySteps(E &env, Rec &r) {
  std::vector<uint8_t> a(kSub), b(kSub);
  uint32_t total = std::min(ptable::roundUp(r.len, kStep), r.size);
  while (r.done < total) {
    for (uint32_t p = 0; p < kStep; p += kSub) {
      uint32_t o = r.done + p;
      if (!env.read(r.from + o, a.data(), kSub)) { env.log("[compact] read failed"); return false; }
      if (!env.erase(r.to + o, kSub) || !env.write(r.to + o, a.data(), kSub)) { env.log("[compact] write failed"); return false; }
      if (!env.read(r.to + o, b.data(), kSub) || memcmp(a.data(), b.data(), kSub) != 0) { env.log("[compact] verify failed"); return false; }
    }
    r.done += kStep;
    env.saveRec(r);
    env.progress(r.done, total);
  }
  return true;
}

// 4〜7（写し終えた後）。表の書き込みに失敗したら記録を残す（次の起動で続きからやり直す）
template <class E>
bool finishMove(E &env, Rec &r) {
  if (env.sha(r.to, r.len) != r.sha) {
    env.log("[compact] sha mismatch");
    env.clearRec();
    return false;
  }
  Layout l;
  if (!env.readLayout(l)) return false;
  std::string why;
  Move m{r.from, r.to, r.size};
  if (!movable(l, m, why)) { env.log(("[compact] " + why).c_str()); env.clearRec(); return false; }
  if (!env.writeLayout(withOffset(l, r.from, r.to))) { env.log("[compact] table write failed"); return false; }
  env.moveLedger(r.from, r.to);
  env.clearRec();
  return true;
}

// 1 つ動かす。成功で true
template <class E>
bool runMove(E &env, const Move &m) {
  env.eraseOtadata();   // 移しかけのアプリが起動されないよう、写す前に
  Layout l;
  std::string why;
  if (!env.readLayout(l)) return false;
  if (!movable(l, m, why)) { env.log(("[compact] refused: " + why).c_str()); return false; }
  Rec r;
  r.from = m.from; r.to = m.to; r.size = m.size;
  r.len = env.imageLen(m.from, m.size);
  if (r.len == 0) { env.log("[compact] not an image"); return false; }
  r.sha = env.sha(m.from, r.len);
  if (r.sha.size() != 64) { env.log("[compact] sha failed"); return false; }
  if (!env.saveRec(r)) return false;   // 書く前に記録
  char b[96];
  snprintf(b, sizeof(b), "[compact] move 0x%06x->0x%06x size 0x%x", (unsigned)m.from, (unsigned)m.to, (unsigned)m.size);
  env.log(b);
  return copySteps(env, r) && finishMove(env, r);
}

// 全部を順に動かす。途中で失敗したらそこで止める（それまでの移動は表に反映済み）
template <class E>
bool runMoves(E &env, const std::vector<Move> &mv) {
  for (auto &m : mv)
    if (!runMove(env, m)) return false;
  return true;
}

enum class Resume { None, Done, Forgot, Failed };

// 起動の最初に呼ぶ。記録があれば続きを行う
template <class E>
Resume resume(E &env) {
  Rec r;
  if (!env.loadRec(r)) return Resume::None;
  Layout l;
  if (!env.readLayout(l)) return Resume::Failed;
  const Entry *atFrom = appAt(l, r.from), *atTo = appAt(l, r.to);
  char b[112];
  snprintf(b, sizeof(b), "[compact] resume 0x%06x->0x%06x done 0x%x from=%d to=%d", (unsigned)r.from, (unsigned)r.to, (unsigned)r.done, atFrom != nullptr, atTo != nullptr);
  env.log(b);
  if (atTo && atTo->size == r.size) {   // 表は書けていた。台帳と記録だけ
    env.moveLedger(r.from, r.to);
    env.clearRec();
    return Resume::Done;
  }
  if (atFrom && atFrom->size == r.size) {
    env.eraseOtadata();
    return copySteps(env, r) && finishMove(env, r) ? Resume::Done : Resume::Failed;
  }
  env.log("[compact] record without a matching partition: dropped");
  env.clearRec();
  return Resume::Forgot;
}

}  // namespace compact
