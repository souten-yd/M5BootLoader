// アプリを入れる前の「どこへ書くか」の決め方（src/instplan.h）の試験。
// 目的:
//   1. 中身の無い面（画像ではない区画）を空きとして数え、新しい区画を作るときに表から外して再利用すること。
//   2. 場所が決まらないときは、何も書かないこと。決まったときも、書く範囲が「残す面」（別のアプリ・同じアプリの古い面）や
//      固定の区画に 1 バイトも重ならないこと（重なってよいのは、その場で更新する自分の面・中身の無い面・空けると決めた面だけ）。
// 根拠: 2026-12-08 CoreS3 の実機。中身の無い ota_1（0x480000・0x2B0000）が表に残り、pt は free total=2752512 largest=2097152
//   （すき間だけ）と数えた。2,000,992 バイトの chaoshead（余裕 25% で 0x270000 要る）が「no space」になった。
//   同じとき、同じ id の古い面（ota_3）が壊れた疑いがあった（コードでは書く道は見つからなかった。書く範囲の関門をここで確かめる）。
#include <random>
#include "../src/instplan.h"
#include "check.h"

using namespace ptable;
static const Area kCoreS3 = {0x2D0000, 0xFF0000};

struct P { uint32_t off, size; bool valid; bool sameId; bool backed; uint64_t used; };

static Layout mkLayout(const std::vector<P> &ps) {
  Layout l;
  l.area = kCoreS3;
  Entry f;   // 範囲の外の固定の区画（工場の面）。動かさない
  f.type = T_APP; f.subtype = 0; f.offset = 0x10000; f.size = 0x2C0000;
  snprintf(f.name, sizeof(f.name), "launcher");
  l.fixed.push_back(f);
  for (auto &p : ps) {
    Entry e;
    e.type = T_APP; e.offset = p.off; e.size = p.size;
    l.apps.push_back(e);
  }
  renumber(l);
  return l;
}
static std::vector<instplan::Slot> mkSlots(const std::vector<P> &ps) {
  std::vector<instplan::Slot> v;
  for (auto &p : ps) {
    instplan::Slot s;
    s.off = p.off; s.valid = p.valid; s.sameId = p.sameId; s.backed = p.backed; s.used = p.used;
    v.push_back(s);
  }
  return v;
}
static bool overlaps(const Range &w, uint32_t off, uint32_t size) { return w.off < (uint64_t)off + size && (uint64_t)w.off + w.size > off; }
static const Entry *at(const Layout &l, uint32_t off) {
  for (auto &a : l.apps)
    if (a.offset == off) return &a;
  return nullptr;
}

int main() {
  // 実機と同じ形: すき間は 0xA0000 と 0x200000（合計 2752512・最大 2097152）。ota_1 は中身が無い。chaoshead の古い版は ota_3
  const std::vector<P> dev = {
      {0x2D0000, 0x1B0000, true, false, false, 5},    // ota_0 コンパニオン（SD に元なし）
      {0x480000, 0x2B0000, false, false, false, 0},   // ota_1 中身なし
      {0x730000, 0x200000, true, false, false, 4},    // ota_2
      {0x9D0000, 0x150000, true, true, false, 3},     // ota_3 chaoshead 0.3.0（img=1279872）
      {0xB20000, 0x2D0000, true, false, false, 2},    // ota_4
  };
  const uint32_t kBin = 2000992, kOld = 0x9D0000;
  Layout cur = mkLayout(dev);
  auto slots = mkSlots(dev);

  SECTION("実機の形: すき間だけでは入らない（直す前の数え方）");
  {
    CHECK(totalFree(cur) == 2752512);
    CHECK(largestFree(cur) == 2097152);
    CHECK(sizeFor(kBin) == 0x270000);
    CHECK(planInstall(cur, kOld, kBin).kind == Kind::Failed);
  }

  SECTION("中身の無い面は空きとして数える");
  {
    std::vector<uint32_t> rec;
    Layout e = instplan::reclaimEmpty(cur, slots, -1, &rec);
    CHECK(rec.size() == 1 && rec[0] == 0x480000);
    CHECK(totalFree(e) == 2752512 + 0x2B0000);
    CHECK(largestFree(e) == 0x2B0000);
    CHECK(e.apps.size() == cur.apps.size() - 1);
    CHECK(sameFixed(cur, e));
  }

  SECTION("中身の無い面を再利用して入る（空けるアプリは無い）");
  {
    instplan::Decision d = instplan::decide(cur, slots, kOld, kBin, true);
    CHECK(d.plan.kind == Kind::NewPart);
    CHECK(d.plan.off == 0x480000 && d.plan.size == 0x270000);
    CHECK(d.reclaimed.size() == 1 && d.reclaimed[0] == 0x480000);
    CHECK(d.victims.empty());
    std::string why;
    CHECK(instplan::safe(cur, d, why));
    CHECK(d.writes().size() == 1 && !overlaps(d.writes()[0], kOld, 0x150000));   // 同じ id の古い面には書かない
    // 書いた後の表: 新しい面が 0x480000 に 0x270000。古い面（0x9D0000）は外れる。ほかは同じ
    std::string err;
    CHECK(check(d.plan.next, err));
    CHECK(sameFixed(cur, d.plan.next));
    CHECK(d.plan.removesOld && d.plan.oldOff == kOld);
    const Entry *n = at(d.plan.next, 0x480000);
    CHECK(n && n->size == 0x270000);
    CHECK(at(d.plan.next, kOld) == nullptr);
    CHECK(at(d.plan.next, 0x2D0000) && at(d.plan.next, 0x730000) && at(d.plan.next, 0xB20000));
    CHECK(d.plan.next.apps.size() == 4);
  }

  SECTION("細切れで入らないとき: 詰め直しで入る（何も消さない・ほかの面の位置だけ動く）");
  {
    std::vector<P> full = dev;
    full[1].valid = true;   // ota_1 にも中身がある → すき間だけ。SD に元があるアプリも無い
    Layout l = mkLayout(full);
    for (bool evict : {false, true}) {
      instplan::Decision d = instplan::decide(l, mkSlots(full), kOld, kBin, evict);
      // 空きは合計 2752512・最大 2097152。2026-12-08 は「入らない」だった。今は詰め直して連続の空きを作る
      CHECK(d.plan.kind == Kind::NewPart);
      CHECK(!d.moves.empty());
      CHECK(d.reclaimed.empty() && d.victims.empty());
      for (auto &m : d.moves) CHECK(m.to < m.from);
      std::string why;
      CHECK(instplan::safe(l, d, why));
      std::string err;
      CHECK(check(d.plan.next, err));
    }
  }

  SECTION("合計も足りないときは何も書かない（同じ id の古い面も、ほかの面も）");
  {
    std::vector<P> full = dev;
    full[1].valid = true;
    Layout l = mkLayout(full);
    for (bool evict : {false, true}) {
      instplan::Decision d = instplan::decide(l, mkSlots(full), kOld, 2 * 1024 * 1024 * 2, evict);   // 4MB（余裕込み 5MB）> 合計 2.75MB
      CHECK(d.plan.kind == Kind::Failed);
      CHECK(d.writes().empty() && d.moves.empty());
      CHECK(d.reclaimed.empty() && d.victims.empty());
      CHECK(d.plan.freeTotal == 2752512 && d.plan.freeLargest == 2097152);
      std::string why;
      CHECK(instplan::safe(l, d, why));   // 書かないので安全
    }
    // 大きすぎて、中身の無い面を数えても入らない → やはり何も書かない。空きの数字は、中身の無い面を含めた値
    instplan::Decision d = instplan::decide(cur, slots, kOld, 6 * 1024 * 1024, false);
    CHECK(d.plan.kind == Kind::Failed && d.writes().empty());
    CHECK(d.plan.freeLargest == 0x2B0000);
  }

  SECTION("その場で更新するときは表を変えない（中身の無い面もそのまま）");
  {
    instplan::Decision d = instplan::decide(cur, slots, kOld, 1300000, true);
    CHECK(d.plan.kind == Kind::InPlace && d.plan.off == kOld && d.plan.size == 0x150000);
    CHECK(sameApps(d.plan.next, cur));
    std::string why;
    CHECK(instplan::safe(cur, d, why));
  }

  SECTION("合計も足りなければ（詰め直しでも入らない）、SD に元がある古いアプリを空ける");
  {
    std::vector<P> ps = dev;
    ps[1].valid = true;    // ota_1 にも中身がある（SD に元は無い。空きの合計は 0x2A0000 だけ）
    ps[2].backed = true;   // ota_2 は SD に元がある
    ps[4].backed = true;   // ota_4 も。こちらの方が古い
    instplan::Decision d = instplan::decide(mkLayout(ps), mkSlots(ps), -1, 3200000, true);   // 0x3E0000 要る（合計の空き 0x2A0000 を越える。詰め直しでは入らない）
    CHECK(d.plan.kind == Kind::NewPart);
    CHECK(!d.victims.empty());
    for (uint32_t v : d.victims) CHECK(v == 0x730000 || v == 0xB20000);   // SD に元が無い面・同じ id の面は空けない
    std::string why, err;
    CHECK(instplan::safe(mkLayout(ps), d, why));
    CHECK(check(d.plan.next, err));
    CHECK(at(d.plan.next, 0x2D0000) && at(d.plan.next, kOld));
    // SD が無い機種（空けない）なら入らず、何も書かない
    instplan::Decision n = instplan::decide(mkLayout(ps), mkSlots(ps), -1, 3200000, false);
    CHECK(n.plan.kind == Kind::Failed && n.writes().empty());
  }

  SECTION("関門: 残す面・固定の区画・領域の外へ書く計画は通さない");
  {
    instplan::Decision d = instplan::decide(cur, slots, kOld, kBin, true);
    std::string why;
    instplan::Decision bad = d;
    bad.plan.off = 0x9C0000;   // 古い面（0x9D0000〜）にかかる
    CHECK(!instplan::safe(cur, bad, why) && !why.empty());
    bad = d;
    bad.reclaimed.clear();     // 中身の無い面だと分かっていないなら、ota_1 に重なる計画は通さない
    CHECK(!instplan::safe(cur, bad, why));
    bad = d;
    bad.plan.off = 0x2C0000;   // 領域の手前
    CHECK(!instplan::safe(cur, bad, why));
    bad = d;
    bad.plan.off = 0xDF0000; bad.plan.size = 0x210000;   // 領域の後ろへはみ出す
    CHECK(!instplan::safe(cur, bad, why));
    Layout fx = cur;   // 領域の中にある固定の区画
    Entry f;
    f.type = T_DATA; f.subtype = 0x40; f.offset = 0x500000; f.size = 0x10000;
    snprintf(f.name, sizeof(f.name), "keep");
    fx.fixed.push_back(f);
    CHECK(!instplan::safe(fx, d, why));
    instplan::Decision inpl = instplan::decide(cur, slots, kOld, 1300000, true);
    inpl.plan.size += 0x10000;   // その場の更新は、自分の面とちょうど同じ範囲だけ
    CHECK(!instplan::safe(cur, inpl, why));
  }

  SECTION("いろいろな表で: 入らなければ書かない・入るなら残す面に重ならない");
  {
    std::mt19937 rng(20261208);
    int planned = 0, failed = 0, reused = 0;
    for (int it = 0; it < 4000; it++) {
      std::vector<P> ps;
      uint32_t pos = kCoreS3.start;
      int own = -1;
      while (ps.size() < 10) {
        pos += (rng() % 4) * 0x40000 * (rng() % 3 == 0);   // ときどきすき間
        uint32_t size = (1 + rng() % 48) * 0x10000;
        if ((uint64_t)pos + size > kCoreS3.end) break;
        P p = {pos, size, rng() % 4 != 0, false, rng() % 2 == 0, rng() % 100};
        if (p.valid && own < 0 && rng() % 4 == 0) { p.sameId = true; own = (int)ps.size(); }
        ps.push_back(p);
        pos += size;
      }
      Layout l = mkLayout(ps);
      auto sl = mkSlots(ps);
      int64_t oldOff = own >= 0 ? (int64_t)ps[own].off : -1;
      uint32_t bin = 65536 + rng() % (5 * 1024 * 1024);
      bool evict = rng() % 2;
      instplan::Decision d = instplan::decide(l, sl, oldOff, bin, evict);
      std::string why, err;
      if (d.plan.kind == Kind::Failed) {
        failed++;
        CHECK(d.writes().empty());
        continue;
      }
      planned++;
      if (!d.reclaimed.empty() && d.plan.kind == Kind::NewPart) reused++;
      CHECK(instplan::safe(l, d, why));
      CHECK(d.plan.size >= bin);
      CHECK(check(d.plan.next, err));
      CHECK(sameFixed(l, d.plan.next));
      Range w = d.writes()[0];
      for (auto &p0 : ps) {
        P p = p0;
        p.off = (uint32_t)compact::mapOff(d.moves, p0.off);   // 詰め直しで動いた面は、動いた後の位置で比べる
        bool gone = instplan::has(d.victims, p0.off) || instplan::has(d.reclaimed, p0.off);
        bool ownInPlace = d.plan.kind == Kind::InPlace && p.off == d.plan.off;
        if (!gone && !ownInPlace) CHECK(!overlaps(w, p.off, p.size));   // 残す面（同じ id の古い面を含む）には書かない
        if (instplan::has(d.victims, p0.off)) CHECK(p.valid && p.backed && !p.sameId && evict);
        if (instplan::has(d.reclaimed, p0.off)) CHECK(!p.valid);
        // 中身のある面は、空けると決めたもの・入れ替える自分の古い面のほかは、書いた後の表にそのまま残る
        bool replaced = d.plan.kind == Kind::NewPart && (int64_t)p0.off == oldOff;
        if (p.valid && !instplan::has(d.victims, p0.off) && !replaced) {
          const Entry *e = at(d.plan.next, p.off);
          CHECK(e && e->size == p.size);
        }
      }
    }
    printf("  計画 %d・入らない %d・中身の無い面を再利用 %d\n", planned, failed, reused);
    CHECK(planned > 500 && failed > 100 && reused > 50);
  }
  DONE();
}
