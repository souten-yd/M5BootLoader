// 区画表の部品（機種にも実機にも依らない純粋な関数）。host の単体試験（test/）で検査する。
// 役目: ESP-IDF の区画表（0x8000 の 4KB）を読む・アプリの区画を空きから切り出す・組み立てる（MD5 の行つき）・検査する。
// 機種ごとに違うのは Area（アプリを置ける範囲）だけ。範囲の外（nvs・otadata・工場の面・coredump など）は「固定」として一切動かさない。
// 設計: docs/design.md 4 章（v2）。
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace ptable {

constexpr uint32_t kAlign = 0x10000;       // アプリの区画は 64KB 境界（ESP-IDF の決まり）
constexpr uint32_t kTableOffset = 0x8000;
constexpr uint32_t kTableSize = 0x1000;     // 表の 1 セクター（表そのものは 0xC00 まで）
constexpr size_t kMaxEntries = 0xC00 / 32 - 1;   // MD5 の行の分を引く
constexpr int kMaxApps = 16;                // ota_0〜ota_15
constexpr int kMarginPct = 25;              // 既定の余裕（更新で少し大きくなっても同じ所に入る）
constexpr uint8_t T_APP = 0x00, T_DATA = 0x01;
constexpr uint8_t ST_OTA_MIN = 0x10, ST_OTA_MAX = 0x1F, ST_SPIFFS = 0x82;

struct Area {   // アプリを置ける範囲 [start, end)。StopWatch は 0x2E0000〜0xFF0000
  uint32_t start = 0, end = 0;
};

struct Entry {
  char name[16] = {0};
  uint8_t type = 0, subtype = 0;
  uint32_t offset = 0, size = 0, flags = 0;
};

struct Layout {
  Area area;
  std::vector<Entry> fixed;   // 動かさない区画（nvs・otadata・工場の面・coredump ほか）
  std::vector<Entry> apps;    // ota_N（offset の昇順）
  bool droppedStorage = false;   // 範囲の中の spiffs を外した（アプリの領域に含めた）
};

struct Range { uint32_t off, size; };

inline uint32_t roundUp(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }
inline bool isOta(const Entry &e) { return e.type == T_APP && e.subtype >= ST_OTA_MIN && e.subtype <= ST_OTA_MAX; }

// 区画の大きさ = (bin + 余裕) を 64KB へ切り上げ
inline uint32_t sizeFor(uint32_t binSize, int pct = kMarginPct) {
  uint64_t v = (uint64_t)binSize + ((uint64_t)binSize * pct + 99) / 100;
  uint32_t s = roundUp((uint32_t)v, kAlign);
  return s < kAlign ? kAlign : s;
}

// ---------------------------------------------------------------- MD5（RFC 1321。ESP-IDF の表の MD5 行に使う）
namespace detail {
struct Md5 {
  uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
  uint64_t len = 0;
  uint8_t buf[64];
  size_t n = 0;
  static uint32_t rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }
  void block(const uint8_t *p) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
        0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
        0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
        0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
        0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
        0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t M[16];
    for (int i = 0; i < 16; i++) M[i] = p[i * 4] | (p[i * 4 + 1] << 8) | (p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);
    uint32_t A = a, B = b, C = c, D = d;
    for (int i = 0; i < 64; i++) {
      uint32_t F;
      int g;
      if (i < 16) { F = (B & C) | (~B & D); g = i; }
      else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) & 15; }
      else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) & 15; }
      else { F = C ^ (B | ~D); g = (7 * i) & 15; }
      F = F + A + K[i] + M[g];
      A = D; D = C; C = B;
      B = B + rol(F, S[i]);
    }
    a += A; b += B; c += C; d += D;
  }
  void update(const uint8_t *p, size_t l) {
    len += l;
    while (l--) {
      buf[n++] = *p++;
      if (n == 64) { block(buf); n = 0; }
    }
  }
  void finish(uint8_t out[16]) {
    uint64_t bits = len * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    pad = 0;
    while (n != 56) update(&pad, 1);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (8 * i));
    update(lb, 8);
    uint32_t v[4] = {a, b, c, d};
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++) out[i * 4 + j] = (uint8_t)(v[i] >> (8 * j));
  }
};
}  // namespace detail

inline void md5(const uint8_t *p, size_t n, uint8_t out[16]) {
  detail::Md5 m;
  m.update(p, n);
  m.finish(out);
}

// ---------------------------------------------------------------- 読む・組み立てる
inline std::string nameOf(const Entry &e) { return std::string(e.name, strnlen(e.name, 16)); }

// 4KB の表を読む。MD5 の行を検べる。範囲の中の spiffs は dropSpiffs なら外す（storage をアプリの領域へ含める）。
// 範囲の中にあるそのほかのデータ区画は「固定」のまま残し、空きの計算で避ける。
inline bool parse(const uint8_t *bin, size_t n, const Area &area, bool dropSpiffs, Layout &out, std::string &err) {
  out = Layout();
  out.area = area;
  std::vector<Entry> all;
  bool md5ok = false, end = false;
  detail::Md5 m;
  for (size_t i = 0; i + 32 <= n && i < 0xC00; i += 32) {
    const uint8_t *p = bin + i;
    if (p[0] == 0xEB && p[1] == 0xEB) {
      uint8_t d[16];
      detail::Md5 mm = m;
      mm.finish(d);
      if (memcmp(d, p + 16, 16) != 0) { err = "MD5 が合いません"; return false; }
      md5ok = true;
      end = true;
      break;
    }
    if (p[0] == 0xFF && p[1] == 0xFF) { end = true; break; }
    if (p[0] != 0xAA || p[1] != 0x50) { err = "区画表の magic が違います"; return false; }
    m.update(p, 32);
    Entry e;
    e.type = p[2];
    e.subtype = p[3];
    memcpy(&e.offset, p + 4, 4);
    memcpy(&e.size, p + 8, 4);
    memcpy(e.name, p + 12, 16);
    e.name[15] = 0;
    memcpy(&e.flags, p + 28, 4);
    all.push_back(e);
  }
  if (!end) { err = "区画表の終わりがありません"; return false; }
  if (!md5ok) { err = "MD5 の行がありません"; return false; }
  for (auto &e : all) {
    if (isOta(e)) out.apps.push_back(e);
    else if (dropSpiffs && e.type == T_DATA && e.subtype == ST_SPIFFS && e.offset >= area.start && e.offset + e.size <= area.end) out.droppedStorage = true;
    else out.fixed.push_back(e);
  }
  std::sort(out.apps.begin(), out.apps.end(), [](const Entry &a, const Entry &b) { return a.offset < b.offset; });
  return true;
}

// 区画の名前と subtype を、offset の順に ota_0, ota_1, … へ振り直す
inline void renumber(Layout &l) {
  std::sort(l.apps.begin(), l.apps.end(), [](const Entry &a, const Entry &b) { return a.offset < b.offset; });
  for (size_t i = 0; i < l.apps.size(); i++) {
    Entry &e = l.apps[i];
    e.type = T_APP;
    e.subtype = (uint8_t)(ST_OTA_MIN + i);
    memset(e.name, 0, 16);
    snprintf(e.name, 16, "ota_%d", (int)i);
  }
}

inline std::vector<Entry> merged(const Layout &l) {
  std::vector<Entry> v = l.fixed;
  v.insert(v.end(), l.apps.begin(), l.apps.end());
  std::stable_sort(v.begin(), v.end(), [](const Entry &a, const Entry &b) { return a.offset < b.offset; });
  return v;
}

// ESP-IDF の形式（gen_esp32part.py と同じ）: 32 バイトの項目を offset 順に並べ、最後に MD5 の行（EB EB + FF×14 + 項目全部の MD5）。残りは 0xFF。
inline std::vector<uint8_t> build(const Layout &layout) {
  Layout l = layout;
  renumber(l);
  std::vector<uint8_t> out(kTableSize, 0xFF);
  size_t pos = 0;
  detail::Md5 m;
  for (auto &e : merged(l)) {
    uint8_t *p = out.data() + pos;
    p[0] = 0xAA;
    p[1] = 0x50;
    p[2] = e.type;
    p[3] = e.subtype;
    memcpy(p + 4, &e.offset, 4);
    memcpy(p + 8, &e.size, 4);
    memset(p + 12, 0, 16);
    memcpy(p + 12, e.name, strnlen(e.name, 16));
    memcpy(p + 28, &e.flags, 4);
    m.update(p, 32);
    pos += 32;
  }
  uint8_t *p = out.data() + pos;
  p[0] = 0xEB;
  p[1] = 0xEB;
  memset(p + 2, 0xFF, 14);
  m.finish(p + 16);
  return out;
}

// gen_esp32part.py へ渡す CSV（試験で突き合わせる）
inline std::string toCsv(const Layout &layout) {
  Layout l = layout;
  renumber(l);
  std::string s;
  for (auto &e : merged(l)) {
    const char *t = e.type == T_APP ? "app" : "data";
    char line[160];
    snprintf(line, sizeof(line), "%s,%s,0x%x,0x%x,0x%x,%s\n", nameOf(e).c_str(), t, e.subtype, e.offset, e.size, e.flags ? "encrypted" : "");
    s += line;
  }
  return s;
}

// 人が読む 1 区画 1 行（書き換えの前後にシリアルへ出す）
inline std::string dump(const Layout &layout, const char *title) {
  Layout l = layout;
  renumber(l);
  std::string s = std::string("--- ") + title + " ---\n";
  for (auto &e : merged(l)) {
    char line[120];
    snprintf(line, sizeof(line), "%-8s type=0x%02x sub=0x%02x off=0x%06x size=0x%06x\n", nameOf(e).c_str(), e.type, e.subtype, e.offset, e.size);
    s += line;
  }
  return s;
}

// ---------------------------------------------------------------- 検査
// 重なりなし・境界・大きさ・数・表に収まること。固定の区画が範囲の外にあるものは触れない（範囲の中の固定は避けて数える）
inline bool check(const Layout &l, std::string &err) {
  if (l.apps.size() > (size_t)kMaxApps) { err = "アプリの区画が 16 個を超えます"; return false; }
  if (l.fixed.size() + l.apps.size() > kMaxEntries) { err = "区画表の項目が多すぎます"; return false; }
  for (auto &a : l.apps) {
    if (a.offset % kAlign || a.size % kAlign || a.size == 0) { err = "アプリの区画が 64KB 境界ではありません"; return false; }
    if (a.offset < l.area.start || (uint64_t)a.offset + a.size > l.area.end) { err = "アプリの区画が範囲の外です"; return false; }
  }
  std::vector<Entry> v = merged(l);
  for (size_t i = 0; i + 1 < v.size(); i++)
    if ((uint64_t)v[i].offset + v[i].size > v[i + 1].offset) { err = "区画が重なっています: " + nameOf(v[i]) + " と " + nameOf(v[i + 1]); return false; }
  return true;
}

// 固定の区画が元の表と同じか（書き換えで動かしていないことの確認。外した spiffs だけは違ってよい）
inline bool sameFixed(const Layout &a, const Layout &b) {
  if (a.fixed.size() != b.fixed.size()) return false;
  for (size_t i = 0; i < a.fixed.size(); i++) {
    const Entry &x = a.fixed[i], &y = b.fixed[i];
    if (x.type != y.type || x.subtype != y.subtype || x.offset != y.offset || x.size != y.size || x.flags != y.flags || nameOf(x) != nameOf(y)) return false;
  }
  return true;
}

// ---------------------------------------------------------------- 空き
inline std::vector<Range> freeRanges(const Layout &l) {
  std::vector<Range> used;
  for (auto &e : merged(l))
    if (e.offset + (uint64_t)e.size > l.area.start && e.offset < l.area.end) used.push_back({e.offset, e.size});
  std::vector<Range> out;
  uint32_t cur = l.area.start;
  for (auto &u : used) {
    if (u.off > cur) out.push_back({cur, u.off - cur});
    uint64_t e = (uint64_t)u.off + u.size;
    if (e > cur) cur = e > l.area.end ? l.area.end : (uint32_t)e;
  }
  if (cur < l.area.end) out.push_back({cur, l.area.end - cur});
  return out;
}
inline uint32_t totalFree(const Layout &l) {
  uint32_t t = 0;
  for (auto &r : freeRanges(l)) t += r.size;
  return t;
}
inline uint32_t largestFree(const Layout &l) {
  uint32_t t = 0;
  for (auto &r : freeRanges(l)) t = std::max(t, r.size);
  return t;
}
// first-fit: 先頭から見て最初に入る空き。無ければ -1
inline int64_t firstFit(const Layout &l, uint32_t size) {
  for (auto &r : freeRanges(l))
    if (r.size >= size) return r.off;
  return -1;
}

// ---------------------------------------------------------------- 計画（表を作るだけ。書くのは呼び出し側）
enum class Kind { Failed, InPlace, NewPart };

struct Plan {
  Kind kind = Kind::Failed;
  uint32_t off = 0, size = 0;    // 書く先
  Layout next;                   // 書いた後の表（InPlace は元と同じ）
  bool removesOld = false;       // 成功後に古い区画を外す（別の空きへ移すとき）
  uint32_t oldOff = 0;
  // 入らないとき
  uint32_t need = 0, shortBytes = 0, freeTotal = 0, freeLargest = 0;
  bool fragmented = false;       // 合計は足りるが連続でない
  std::vector<uint32_t> hints;   // 消すと入る区画の offset（古い版自身も含む）
  std::string msg;
};

inline Layout withoutApp(const Layout &l, uint32_t off) {
  Layout r = l;
  r.apps.erase(std::remove_if(r.apps.begin(), r.apps.end(), [&](const Entry &e) { return e.offset == off; }), r.apps.end());
  renumber(r);
  return r;
}

// 入れる・更新する。oldOff = 今ある区画の offset（無ければ -1）
inline Plan planInstall(const Layout &l, int64_t oldOff, uint32_t binSize, int pct = kMarginPct) {
  Plan p;
  uint32_t want = sizeFor(binSize, pct);
  p.need = want;
  if (oldOff >= 0)
    for (auto &a : l.apps)
      if (a.offset == (uint32_t)oldOff && a.size >= binSize) {   // 今の区画に入る → その場で更新
        p.kind = Kind::InPlace;
        p.off = a.offset;
        p.size = a.size;
        p.next = l;
        return p;
      }
  int64_t at = firstFit(l, want);
  if (at >= 0 && (int)l.apps.size() < kMaxApps) {
    p.kind = Kind::NewPart;
    p.off = (uint32_t)at;
    p.size = want;
    p.next = l;
    Entry e;
    e.type = T_APP;
    e.offset = p.off;
    e.size = p.size;
    p.next.apps.push_back(e);
    if (oldOff >= 0) {
      p.removesOld = true;
      p.oldOff = (uint32_t)oldOff;
      p.next.apps.erase(std::remove_if(p.next.apps.begin(), p.next.apps.end(), [&](const Entry &x) { return x.offset == (uint32_t)oldOff; }), p.next.apps.end());
    }
    renumber(p.next);
    return p;
  }
  p.freeTotal = totalFree(l);
  p.freeLargest = largestFree(l);
  if (at >= 0) {   // 16 個の上限
    p.msg = "アプリの区画が 16 個になっています";
  } else {
    p.fragmented = p.freeTotal >= want;
    p.shortBytes = want - p.freeLargest;
  }
  for (auto &a : l.apps) {
    Layout t = withoutApp(l, a.offset);
    if (firstFit(t, want) >= 0) p.hints.push_back(a.offset);
  }
  return p;
}

inline Plan planRemove(const Layout &l, uint32_t off) {
  Plan p;
  p.next = withoutApp(l, off);
  p.kind = p.next.apps.size() == l.apps.size() ? Kind::Failed : Kind::InPlace;
  p.off = off;
  return p;
}

// 入っているアプリの中身（画像の長さ。0 = 画像ではない）に合わせて、区画を「中身＋余裕」へ縮める。中身の先頭は動かさない。
// 画像でない区画は表から外す。小さくするだけで、大きくはしない。
inline Layout planMigrate(const Layout &l, const std::map<uint32_t, uint32_t> &imgLen, int pct = kMarginPct) {
  Layout r = l;
  r.apps.clear();
  for (auto a : l.apps) {
    auto it = imgLen.find(a.offset);
    uint32_t len = it == imgLen.end() ? 0 : it->second;
    if (len == 0) continue;
    uint32_t s = sizeFor(len, pct);
    if (s < a.size) a.size = s;
    r.apps.push_back(a);
  }
  renumber(r);
  return r;
}

inline bool sameApps(const Layout &a, const Layout &b) {
  if (a.apps.size() != b.apps.size()) return false;
  for (size_t i = 0; i < a.apps.size(); i++)
    if (a.apps[i].offset != b.apps[i].offset || a.apps[i].size != b.apps[i].size) return false;
  return true;
}

}  // namespace ptable
