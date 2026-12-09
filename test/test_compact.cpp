// アプリの区画の詰め直し（src/compact.h）の試験。
// 目的:
//   1. planCompact: 動かさずに入るなら空・合計が足りなければ失敗・動かすときは「to < from・64KB 境界・移した後の表が重ならない・領域の中・
//      必要な連続の空きができる・できた時点で止める」を、StopWatch の実際の表と乱数の表（数千通り）で確かめる。
//   2. 実行（runMove / resume）: 偽のフラッシュ（NOR の模型: 消した所にしか書けない）と偽の台帳で、全ての操作の前・後・途中（消去・書き込みの
//      半分）で電源が切れても、記録から続けて終わること。重なりのある移動（to+size > from）でも元の像を壊さないこと。
//      otadata が残ったまま移し先を書かないこと（移しかけのアプリが起動されない）。
// 根拠: 2026-12-09 StopWatch の実機。自己更新（2,504,512 B）が「合計 2.8MB・連続 1.6MB」で断られた（細切れ）。docs/design.md 13.3。
#include <map>
#include <random>
#include "../src/instplan.h"
#include "../src/image.h"
#include "check.h"

using namespace ptable;
using compact::Move;

static Entry mk(uint32_t off, uint32_t size) {
  Entry e;
  e.type = T_APP; e.offset = off; e.size = size;
  return e;
}
static Layout swLayout(std::vector<std::pair<uint32_t, uint32_t>> apps) {
  Layout l;
  l.area = {0x2E0000, 0xFF0000};
  Entry f;
  f.type = T_APP; f.subtype = 0; f.offset = 0x20000; f.size = 0x2C0000;
  snprintf(f.name, sizeof(f.name), "launcher");
  l.fixed.push_back(f);
  for (auto &a : apps) l.apps.push_back(mk(a.first, a.second));
  renumber(l);
  return l;
}
// 計画の性質（どの表でも成り立つこと）
static bool planOk(const Layout &l, uint32_t need, const compact::CompactPlan &p) {
  if (!p.ok) return p.moves.empty();
  Layout run = l;
  for (size_t i = 0; i < p.moves.size(); i++) {
    const Move &m = p.moves[i];
    if (!(m.to < m.from) || m.to % kAlign || m.from % kAlign || m.size % kAlign) return false;
    std::string why;
    if (!compact::movable(run, m, why)) return false;   // 重ならない・領域の中（check）
    run = compact::withOffset(run, m.from, m.to);
    bool enough = largestFree(run) >= need;
    if (i + 1 < p.moves.size() && enough) return false;   // 足りたのに続けて動かした
    if (i + 1 == p.moves.size() && !enough) return false;
  }
  std::string why;
  if (!check(run, why)) return false;
  if (!sameApps(run, p.next)) return false;
  if (p.moves.empty() && largestFree(l) < need) return false;
  return largestFree(p.next) >= need;
}

// ---------------------------------------------------------------- 偽の機器
struct PowerCut {};
struct Fake {
  std::vector<uint8_t> flash;
  Layout layout;
  std::string rec;
  bool otaValid = true;      // otadata が有効（消すと false）
  bool violation = false;    // otadata が有効なまま移し先を消した・書いた
  struct V { bool isU = false; uint32_t u = 0; std::string s; };
  std::map<std::string, V> kv;
  std::map<uint32_t, uint32_t> lens;   // 区画の開始位置 → 画像の長さ（模型の都合。imageLen は実際の見出しから求める）
  // 電源断
  int ops = 0, cutAt = -1, mode = 0;   // mode 0 = 操作の前で切れる / 1 = 操作の後で切れる / 2 = 消去・書き込みの途中（半分）で切れる
  int moveWrites = 0;

  explicit Fake(size_t n) : flash(n, 0xFF) {}
  // 1 つの操作。f が実際の操作、half が途中までの操作
  template <class F, class H>
  void act(F f, H half) {
    ops++;
    bool hit = ops == cutAt;
    if (hit && mode == 0) throw PowerCut{};
    if (hit && mode == 2) { half(); throw PowerCut{}; }
    f();
    if (hit && mode == 1) throw PowerCut{};
  }
  bool read(uint32_t off, uint8_t *p, size_t n) { memcpy(p, flash.data() + off, n); return true; }
  bool erase(uint32_t off, uint32_t n) {
    if (otaValid) violation = true;
    act([&] { memset(flash.data() + off, 0xFF, n); }, [&] { memset(flash.data() + off, 0xFF, n / 2); });
    return true;
  }
  bool write(uint32_t off, const uint8_t *p, size_t n) {
    if (otaValid) violation = true;
    auto put = [&](size_t k) {
      for (size_t i = 0; i < k; i++) {
        if (flash[off + i] != 0xFF && flash[off + i] != p[i]) violation = true;   // 消していない所へ書いた
        flash[off + i] &= p[i];
      }
    };
    act([&] { put(n); }, [&] { put(n / 2); });
    return true;
  }
  static std::string fnv(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    char b[20];
    snprintf(b, sizeof(b), "%016llx", (unsigned long long)h);
    std::string s = b;
    return s + s + s + s;
  }
  std::string sha(uint32_t off, uint32_t len) { return fnv(flash.data() + off, len); }
  uint32_t imageLen(uint32_t off, uint32_t size) {
    return image::length([&](uint32_t o, uint8_t *b, size_t n) { return read(off + o, b, n); }, size);
  }
  bool readLayout(Layout &l) { l = layout; return true; }
  bool writeLayout(const Layout &l) {
    std::string why;
    if (!check(l, why)) { violation = true; return false; }
    act([&] { layout = l; }, [&] {});
    return true;
  }
  void eraseOtadata() { act([&] { otaValid = false; }, [&] {}); }
  bool saveRec(const compact::Rec &r) { act([&] { rec = compact::encode(r); }, [&] {}); return true; }
  bool loadRec(compact::Rec &r) { return !rec.empty() && compact::decode(rec, r); }
  void clearRec() { act([&] { rec.clear(); }, [&] {}); }
  // 台帳
  bool getS(const std::string &k, std::string &v) { auto i = kv.find(k); if (i == kv.end() || i->second.isU) return false; v = i->second.s; return true; }
  bool hasK(const std::string &k) { return kv.count(k) > 0; }
  uint32_t getU(const std::string &k, uint32_t def) { auto i = kv.find(k); return i == kv.end() || !i->second.isU ? def : i->second.u; }
  void putU(const std::string &k, uint32_t v) { act([&] { V x; x.isU = true; x.u = v; kv[k] = x; }, [&] {}); }
  void moveKey(const std::string &a, const std::string &b) {
    V x = kv[a];
    act([&] { kv[b] = x; }, [&] {});
    act([&] { kv.erase(a); }, [&] {});
  }
  void moveLedger(uint32_t from, uint32_t to) { compact::moveLedger(*this, from, to); }
  void progress(uint32_t, uint32_t) {}
  void log(const char *) {}
};

// 像を作る: 見出し（image.h が読める形）＋乱数。長さは image::length が返す値
static uint32_t makeImage(Fake &f, uint32_t off, uint32_t size, uint32_t segLen, std::mt19937 &rng) {
  uint8_t *p = f.flash.data() + off;
  for (uint32_t i = 0; i < size; i++) p[i] = (uint8_t)(rng() & 0xFF) | 1;   // 0xFF 以外（消えていないことを見分けやすく）
  p[0] = 0xE9; p[1] = 1; p[23] = 0;
  memcpy(p + 24 + 4, &segLen, 4);
  return image::length([&](uint32_t o, uint8_t *b, size_t n) { memcpy(b, p + o, n); return true; }, size);
}

struct World {
  Fake f;
  std::vector<std::pair<uint32_t, std::string>> imgs;   // 元の位置 → 先頭 len の sha（中身が壊れていないことの照合）
  std::vector<uint32_t> lens, origOffs;
  explicit World(size_t n) : f(n) {}
};

// 区画 {off, size} の列から世界を作る（各アプリは区画の大きさの 7 割ほどの像）。台帳 p<off>・O_<id>・h<off>・u<off> を持たせる
static void build(World &w, const Layout &l, std::mt19937 &rng) {
  w.f.layout = l;
  for (size_t i = 0; i < l.apps.size(); i++) {
    const Entry &a = l.apps[i];
    uint32_t seg = (a.size * 7 / 10) & ~15u;
    if (seg < 64) seg = 64;
    uint32_t len = makeImage(w.f, a.offset, a.size, seg, rng);
    w.lens.push_back(len);
    w.origOffs.push_back(a.offset);
    w.imgs.push_back({a.offset, w.f.sha(a.offset, len)});
    char k[24];
    snprintf(k, sizeof(k), "p%x", (unsigned)a.offset);
    std::string id = "app" + std::to_string(i);
    w.f.kv[k].s = id + "|1.0";
    snprintf(k, sizeof(k), "h%x", (unsigned)a.offset);
    w.f.kv[k].s = "sha" + id;
    snprintf(k, sizeof(k), "u%x", (unsigned)a.offset);
    w.f.kv[k].isU = true; w.f.kv[k].u = (uint32_t)i + 1;
    w.f.kv[("O_" + id).substr(0, 15)].isU = true;
    w.f.kv[("O_" + id).substr(0, 15)].u = a.offset;
  }
  w.f.kv["lastoff"].isU = true;
  w.f.kv["lastoff"].u = l.apps.empty() ? 0 : l.apps.back().offset;
}

// 世界の整合: 表が正しく、どのアプリも（元の位置にあれ移した先にあれ）中身が元と同じ。台帳が今の位置で引ける。記録なし
static bool consistent(World &w, bool expectRecClear = true) {
  std::string why;
  if (!check(w.f.layout, why)) { printf("  layout: %s\n", why.c_str()); return false; }
  if (w.f.violation) { printf("  violation\n"); return false; }
  if (expectRecClear && !w.f.rec.empty()) { printf("  record left\n"); return false; }
  if (w.f.layout.apps.size() != w.imgs.size()) { printf("  app count\n"); return false; }
  // 順序は変わらない: i 番目のアプリが i 番目
  for (size_t i = 0; i < w.imgs.size(); i++) {
    const Entry &a = w.f.layout.apps[i];
    if (a.offset > w.imgs[i].first) { printf("  moved up\n"); return false; }
    if (w.f.sha(a.offset, w.lens[i]) != w.imgs[i].second) { printf("  content of app %zu broken (at 0x%x)\n", i, a.offset); return false; }
    char k[24];
    std::string id = "app" + std::to_string(i);
    snprintf(k, sizeof(k), "p%x", (unsigned)a.offset);
    if (w.f.kv.count(k) == 0 || w.f.kv[k].s != id + "|1.0") { printf("  ledger p for app %zu\n", i); return false; }
    snprintf(k, sizeof(k), "h%x", (unsigned)a.offset);
    if (w.f.kv.count(k) == 0 || w.f.kv[k].s != "sha" + id) { printf("  ledger h\n"); return false; }
    snprintf(k, sizeof(k), "u%x", (unsigned)a.offset);
    if (w.f.kv.count(k) == 0 || w.f.kv[k].u != i + 1) { printf("  ledger u\n"); return false; }
    std::string ok = ("O_" + id).substr(0, 15);
    if (w.f.kv[ok].u != a.offset) { printf("  ledger O_ %zu\n", i); return false; }
  }
  // 旧キーが残らない（p の数 = アプリの数）
  size_t np = 0;
  for (auto &kv : w.f.kv) if (kv.first[0] == 'p' && kv.first.size() > 1 && isxdigit((unsigned char)kv.first[1])) np++;
  if (np != w.imgs.size()) { printf("  stale p keys %zu\n", np); return false; }
  if (w.f.kv["lastoff"].u != w.f.layout.apps.back().offset) { printf("  lastoff\n"); return false; }
  return true;
}

int main() {
  // ---------------------------------------------------------------- 1. StopWatch の実際の表
  SECTION("StopWatch の実際の表（自己更新 2,504,512 B）");
  {
    // 実機: ota_0 1152K / ota_1 4224K / ota_2 1152K / ota_3 2752K / ota_4 2496K。空きは末尾 1.6MB だけ
    Layout real = swLayout({{0x2E0000, 0x120000}, {0x400000, 0x420000}, {0x820000, 0x120000}, {0x940000, 0x2B0000}, {0xBF0000, 0x270000}});
    CHECK(totalFree(real) == 0x190000 && largestFree(real) == 0x190000);
    // ota_2 が中身の無い面（空きとして数える）だと、合計 2.8MB・連続 1.6MB
    std::vector<instplan::Slot> slots;
    for (auto &a : real.apps) { instplan::Slot s; s.off = a.offset; s.valid = a.offset != 0x820000; slots.push_back(s); }
    const uint32_t kSelf = 2504512;
    // 余裕 25% では 3.0MB 必要で、合計 2.75MB しか無い → 入らない（詰め直しても足りない）
    instplan::Decision d25 = instplan::decide(real, slots, -1, kSelf, false);
    CHECK(d25.plan.kind == Kind::Failed && d25.moves.empty() && !d25.plan.fragmented);
    // 余裕 0% では 0x270000（2.44MB）。細切れ → 詰め直しで入る
    instplan::Decision d0 = instplan::decide(real, slots, -1, kSelf, false, 0);
    CHECK(d0.plan.kind == Kind::NewPart && d0.plan.size == 0x270000);
    CHECK(d0.moves.size() == 2);
    if (d0.moves.size() == 2) {
      CHECK(d0.moves[0].from == 0x940000 && d0.moves[0].to == 0x820000 && d0.moves[0].size == 0x2B0000);
      CHECK(d0.moves[1].from == 0xBF0000 && d0.moves[1].to == 0xAD0000 && d0.moves[1].size == 0x270000);
      CHECK(d0.plan.off == 0xD40000);   // 動かした後の末尾の空きに入る
    }
    std::string why;
    CHECK(instplan::safe(real, d0, why));
    // 空きとして数えない（ota_2 が画像）なら、詰め直しても合計が足りない
    for (auto &s : slots) s.valid = true;
    instplan::Decision dn = instplan::decide(real, slots, -1, kSelf, false, 0);
    CHECK(dn.plan.kind == Kind::Failed && dn.moves.empty());
    // 3.0MB を求められても、ota_0 も空なら（合計 3.9MB）詰め直しで入る
    Layout r2 = swLayout({{0x400000, 0x420000}, {0x940000, 0x2B0000}, {0xBF0000, 0x270000}});
    compact::CompactPlan c3 = compact::planCompact(r2, 0x300000);
    CHECK(c3.ok && planOk(r2, 0x300000, c3));
    // 動かさずに入る → 空
    compact::CompactPlan c0 = compact::planCompact(real, 0x190000);
    CHECK(c0.ok && c0.moves.empty());
    // 合計が足りない → 失敗
    compact::CompactPlan cf = compact::planCompact(real, 0x190001 + 0xFFFF);
    CHECK(!cf.ok && cf.moves.empty());
    // 3.0MB（0x300000）を ota_2 空きの表へ: 合計 2.75MB で失敗
    Layout r3 = swLayout({{0x2E0000, 0x120000}, {0x400000, 0x420000}, {0x940000, 0x2B0000}, {0xBF0000, 0x270000}});
    CHECK(!compact::planCompact(r3, 0x300000).ok);
    compact::CompactPlan c25 = compact::planCompact(r3, 0x270000);
    CHECK(c25.ok && c25.moves.size() == 2 && planOk(r3, 0x270000, c25));
  }

  // ---------------------------------------------------------------- 2. 乱数の表
  SECTION("乱数の表（planCompact の性質）");
  {
    std::mt19937 rng(12345);
    int moved = 0, tried = 0, failed = 0;
    for (int it = 0; it < 6000; it++) {
      Layout l;
      l.area = {0x2E0000, 0xFF0000};
      Entry f;
      f.type = T_APP; f.subtype = 0; f.offset = 0x20000; f.size = 0x2C0000;
      snprintf(f.name, sizeof(f.name), "launcher");
      l.fixed.push_back(f);
      if (rng() % 4 == 0) {   // 領域の中の固定の区画（動かさない）
        Entry d;
        d.type = T_DATA; d.subtype = 0x82; d.offset = 0x2E0000 + (uint32_t)(rng() % 150) * 0x10000; d.size = (1 + rng() % 4) * 0x10000;
        snprintf(d.name, sizeof(d.name), "keep");
        l.fixed.push_back(d);
      }
      uint32_t cur = 0x2E0000;
      while (l.apps.size() < 10) {
        cur += (rng() % 4 == 0 ? (rng() % 14) : (rng() % 3)) * 0x10000;
        uint32_t sz = (1 + rng() % 40) * 0x10000;
        if (cur + sz > 0xFF0000) break;
        bool hit = false;
        for (auto &fx : l.fixed) hit |= fx.offset < cur + sz && fx.offset + fx.size > cur;
        if (hit) { cur += 0x10000; continue; }
        l.apps.push_back(mk(cur, sz));
        cur += sz;
      }
      renumber(l);
      uint32_t need = (1 + rng() % 90) * 0x10000;
      compact::CompactPlan p = compact::planCompact(l, need);
      tried++;
      CHECK(planOk(l, need, p));
      if (p.ok && !p.moves.empty()) moved++;
      if (!p.ok) {
        failed++;
        // 失敗するのは、合計が足りないか、領域の中の固定の区画が邪魔なときだけ
        bool hasFixedInside = l.fixed.size() > 1;
        CHECK(totalFree(l) < need || hasFixedInside);
      } else if (l.fixed.size() == 1) {
        CHECK(totalFree(l) >= need);
      }
      if (l.fixed.size() == 1 && totalFree(l) >= need) CHECK(p.ok);   // 固定が邪魔しないなら、合計が足りれば必ず入る
    }
    printf("  表 %d 通り・詰め直しあり %d・失敗 %d\n", tried, moved, failed);
    CHECK(moved > 500);
  }

  // ---------------------------------------------------------------- 3. 記録の符号化
  SECTION("記録の符号化");
  {
    compact::Rec r;
    r.from = 0x940000; r.to = 0x820000; r.size = 0x2B0000; r.len = 0x1F0123; r.done = 0x30000;
    r.sha = std::string(64, 'a');
    compact::Rec q;
    CHECK(compact::decode(compact::encode(r), q));
    CHECK(q.from == r.from && q.to == r.to && q.size == r.size && q.len == r.len && q.done == r.done && q.sha == r.sha);
    CHECK(!compact::decode("", q));
    CHECK(!compact::decode("1|940000|820000|2b0000|1f0123|30001|" + r.sha, q));       // done が 64KB の倍数でない
    CHECK(!compact::decode("1|820000|940000|2b0000|1f0123|30000|" + r.sha, q));       // to > from
    CHECK(!compact::decode("1|940000|820000|2b0000|1f0123|30000|" + std::string(63, 'a'), q));
    CHECK(!compact::decode("2|940000|820000|2b0000|1f0123|30000|" + r.sha, q));
  }

  // ---------------------------------------------------------------- 4. 実行（電源断を全部試す）
  SECTION("実行: 重なりのある移動・電源断");
  // 小さな領域: 0x100000〜0x500000。アプリ A(0x100000 3 個分)・B(0x1C0000..) など。後ろへ詰めた空きは細切れ
  struct Scn { std::vector<std::pair<uint32_t, uint32_t>> apps; uint32_t need; };
  auto small = [&](std::vector<std::pair<uint32_t, uint32_t>> v) {
    Layout l;
    l.area = {0x100000, 0x500000};
    Entry f;
    f.type = T_APP; f.subtype = 0; f.offset = 0x10000; f.size = 0xF0000;
    snprintf(f.name, sizeof(f.name), "launcher");
    l.fixed.push_back(f);
    for (auto &a : v) l.apps.push_back(mk(a.first, a.second));
    renumber(l);
    return l;
  };
  std::vector<Scn> scns = {
      // 下に 1 個分の空き: B が 1 個分だけ下がる（to+size > from。重なる）
      {{{0x110000, 0x40000}, {0x160000, 0x50000}, {0x2C0000, 0x40000}}, 0x300000},
      // 下に 3 個分の空き: 2 つ目のアプリは重ならずに移る・3 つ動かす必要
      {{{0x140000, 0x30000}, {0x190000, 0x50000}, {0x240000, 0x30000}, {0x3A0000, 0x40000}}, 0x1B0000},
      // 大きく重なる: 1 個分だけ下がる大きなアプリ
      {{{0x110000, 0x20000}, {0x130000, 0x120000}, {0x3E0000, 0x30000}}, 0x2D0000 - 0x100000 + 0x10000},
  };
  long totalRuns = 0;
  for (size_t si = 0; si < scns.size(); si++) {
    Layout l = small(scns[si].apps);
    compact::CompactPlan plan = compact::planCompact(l, scns[si].need);
    CHECK(plan.ok);
    CHECK(planOk(l, scns[si].need, plan));
    CHECK(!plan.moves.empty());
    bool overlapMove = false;
    for (auto &m : plan.moves) overlapMove |= m.to + m.size > m.from;
    if (si == 0 || si == 2) CHECK(overlapMove);   // 重なりのある移動を含む
    std::mt19937 rng(777 + si);
    World base(0x600000);
    build(base, l, rng);
    // 電源断なしで全部
    {
      World w = base;
      CHECK(compact::runMoves(w.f, plan.moves));
      CHECK(consistent(w));
      CHECK(largestFree(w.f.layout) >= scns[si].need);
      CHECK(sameApps(w.f.layout, plan.next));
      CHECK(!w.f.otaValid);
      // 台帳の鍵が旧位置に残らない
      for (auto &m : plan.moves) {
        char k[24];
        snprintf(k, sizeof(k), "p%x", (unsigned)m.from);
        CHECK(w.f.kv.count(k) == 0 || w.f.layout.apps.size() == 0);
      }
    }
    // 電源断: k 番目の操作の前・後・途中。切れた後に resume → 残りを計画し直して実行 → 整合
    int N;
    {
      World w = base;
      CHECK(compact::runMoves(w.f, plan.moves));
      N = w.f.ops;
    }
    int runs = 0;
    for (int mode = 0; mode < 3; mode++) {
      for (int k = 1; k <= N; k++) {
        World w = base;
        w.f.cutAt = k;
        w.f.mode = mode;
        bool cut = false;
        try { compact::runMoves(w.f, plan.moves); } catch (PowerCut &) { cut = true; }
        runs++;
        // 再起動: 記録があれば続ける（電源は戻った）
        w.f.cutAt = -1;
        w.f.otaValid = w.f.otaValid;   // 切れても otadata の状態は残る
        compact::Resume rr = compact::resume(w.f);
        bool ok = consistent(w);
        if (!ok) { printf("  scn %zu mode %d cut %d (cut=%d resume=%d)\n", si, mode, k, cut, (int)rr); CHECK(ok); break; }
        CHECK(rr != compact::Resume::Failed);
        // 切れた直後の表で、ランチャーが起動し、続けて必要な詰め直しを計画し直すと、最後は need の連続の空きができる
        compact::CompactPlan p2 = compact::planCompact(w.f.layout, scns[si].need);
        CHECK(p2.ok);
        if (p2.ok && !compact::runMoves(w.f, p2.moves)) { printf("  rerun failed scn %zu mode %d cut %d\n", si, mode, k); CHECK(false); break; }
        if (!consistent(w) || largestFree(w.f.layout) < scns[si].need) { printf("  final scn %zu mode %d cut %d\n", si, mode, k); CHECK(false); break; }
        // 記録のある間は、移し先を書く前に otadata が消えている（violation は consistent が見る）
      }
    }
    totalRuns += runs;
    printf("  シナリオ %zu: 移動 %zu・操作 %d・電源断の試行 %d\n", si, plan.moves.size(), N, runs);
  }
  printf("  電源断の試行 合計 %ld\n", totalRuns);

  // ---------------------------------------------------------------- 5. 続きの判断
  SECTION("続きの判断（記録だけが残った・どちらにも無い）");
  {
    Layout l = small(scns[0].apps);
    std::mt19937 rng(1);
    World w(0x600000);
    build(w, l, rng);
    CHECK(compact::resume(w.f) == compact::Resume::None);   // 記録なし
    compact::Rec r;
    r.from = 0x300000; r.to = 0x200000; r.size = 0x40000; r.len = 0x20000; r.sha = std::string(64, 'b');
    w.f.rec = compact::encode(r);
    CHECK(compact::resume(w.f) == compact::Resume::Forgot);   // 表のどこにも無い
    CHECK(w.f.rec.empty());
    CHECK(consistent(w));
  }

  // ---------------------------------------------------------------- 6. decide・safe
  SECTION("decide: 詰め直しは LRU より先・safe は移動の範囲も見る");
  {
    // CoreS3 の形（SD あり）。細切れで、LRU でも空けられるアプリがある。詰め直しで入るなら何も消さない
    Layout l;
    l.area = {0x2D0000, 0xFF0000};
    Entry f;
    f.type = T_APP; f.subtype = 0; f.offset = 0x10000; f.size = 0x2C0000;
    snprintf(f.name, sizeof(f.name), "launcher");
    l.fixed.push_back(f);
    l.apps = {mk(0x2D0000, 0x100000), mk(0x500000, 0x100000), mk(0x800000, 0x100000), mk(0xB00000, 0x100000)};
    renumber(l);
    std::vector<instplan::Slot> s;
    for (size_t i = 0; i < l.apps.size(); i++) { instplan::Slot x; x.off = l.apps[i].offset; x.valid = true; x.backed = true; x.used = i + 1; s.push_back(x); }
    // すき間: 0x3D0000〜0x500000 (1.2MB)・0x600000〜0x800000 (2MB)・0x900000〜0xB00000 (2MB)・0xC00000〜0xFF0000 (3.9MB)。最大 3.9MB
    uint32_t bin = 4300000;   // 25% で 5.4MB → 0x560000。合計 9MB 超あるが連続は 3.9MB
    instplan::Decision d = instplan::decide(l, s, -1, bin, true);
    CHECK(d.plan.kind == Kind::NewPart);
    CHECK(!d.moves.empty());
    CHECK(d.victims.empty());      // 何も消さない
    std::string why;
    CHECK(instplan::safe(l, d, why));
    // 詰め直しでも入らない大きさ（合計が足りない）→ 今までどおり LRU
    uint32_t big = 7000000;   // 0x...: 25% で 8.75MB → 0x8C0000。合計 9.2MB だが… 詰め直せば入る
    instplan::Decision d2 = instplan::decide(l, s, -1, big, true);
    CHECK(d2.plan.kind == Kind::NewPart);
    uint32_t huge = 9000000;   // 25% で 11.25MB > 合計 9.2MB → 詰め直しても入らない → LRU
    instplan::Decision d3 = instplan::decide(l, s, -1, huge, true);
    CHECK(d3.moves.empty());
    CHECK(d3.plan.kind == Kind::NewPart && !d3.victims.empty());
    // SD が無い（allowEvict なし）と、詰め直しでも入らなければ失敗
    instplan::Decision d4 = instplan::decide(l, s, -1, huge, false);
    CHECK(d4.plan.kind == Kind::Failed);
    // safe: 移動の範囲が、残す面に重なる決定は拒む
    instplan::Decision bad = d;
    bad.moves[0].to = bad.moves[0].from - 0x10000;   // 1 個分だけ（小さく）…これは自分に重なるだけで可
    // 固定の区画に重なる移動
    instplan::Decision bad2 = d;
    bad2.moves[0] = {0x500000, 0x2D0000 - 0x100000, 0x100000};
    CHECK(!instplan::safe(l, bad2, why));
    // 別のアプリに重なる移動（0x800000 のアプリを 0x500000 の旧区画へ。残る面に重なる）
    instplan::Decision bad3 = d;
    bad3.moves.clear();
    bad3.moves.push_back({0x800000, 0x480000, 0x100000});
    CHECK(!instplan::safe(l, bad3, why));
    // 領域の外
    instplan::Decision bad4 = d;
    bad4.moves.clear();
    bad4.moves.push_back({0x500000, 0x200000, 0x100000});
    CHECK(!instplan::safe(l, bad4, why));
    // 余裕 0%: 自己更新の写し
    instplan::Decision z = instplan::decide(l, s, -1, bin, true, 0);
    CHECK(z.plan.size == roundUp(bin, kAlign));
  }
  DONE();
}
