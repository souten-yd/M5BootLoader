// 目的: Chain（shim/launcher_chain.h）が、道の失敗で次へ落ち、最後は本体（埋め込み）で取れること、全部失敗なら false を返すことを確かめる。
// 根拠: docs/app-guide.md 4.2。SD を抜いた・Wi-Fi が切れた、でも止まらない。HTTP で取った全体だけを SD へ残す（欠けたファイルを残さない）。
#include <cstring>
#include "check.h"
#include "../shim/launcher_chain.h"
using namespace launcher;

struct Fake : Source {
  bool ok; char fill; uint32_t sz; int reads = 0;
  Fake(bool o, char f, uint32_t s = 8) : ok(o), fill(f), sz(s) {}
  bool size(const char *, uint32_t &n) override { if (!ok) return false; n = sz; return true; }
  bool read(const char *, uint32_t, void *out, size_t n) override { reads++; if (!ok) return false; memset(out, fill, n); return true; }
};
struct FakeSink : Sink {
  int puts = 0; uint32_t last = 0;
  bool put(const char *, const void *, uint32_t n) override { puts++; last = n; return true; }
};

static Chain make(Plan p, Source *sd, Source *http, Source *bi, Sink *sink = nullptr) {
  Chain c;
  c.src[(int)Route::Sd] = sd; c.src[(int)Route::Http] = http; c.src[(int)Route::Builtin] = bi;
  c.plan = p; c.sink = sink;
  return c;
}

int main() {
  char b[8];
  Plan full = plan(true, true, true);
  SECTION("先頭の道が取れればそこで返す");
  { Fake sd(true, 'S'), ht(true, 'H'), bi(true, 'B'); Chain c = make(full, &sd, &ht, &bi);
    memset(b, 0, 8); CHECK(c.read("a", 0, b, 4) && b[0] == 'S' && c.last == Route::Sd && ht.reads == 0 && bi.reads == 0); }
  SECTION("SD 失敗 -> HTTP");
  { Fake sd(false, 'S'), ht(true, 'H'), bi(true, 'B'); Chain c = make(full, &sd, &ht, &bi);
    CHECK(c.read("a", 0, b, 4) && b[0] == 'H' && c.last == Route::Http && bi.reads == 0); }
  SECTION("HTTP 失敗 -> 本体");
  { Fake sd(false, 'S'), ht(false, 'H'), bi(true, 'B'); Chain c = make(full, &sd, &ht, &bi);
    CHECK(c.read("a", 0, b, 4) && b[0] == 'B' && c.last == Route::Builtin); }
  SECTION("net 無し・SD 無しは本体だけ（他の道は呼ばれない）");
  { Fake sd(true, 'S'), ht(true, 'H'), bi(true, 'B'); Chain c = make(plan(false, false, false), &sd, &ht, &bi);
    CHECK(c.read("a", 0, b, 4) && b[0] == 'B' && sd.reads == 0 && ht.reads == 0); }
  SECTION("全部失敗なら false");
  { Fake sd(false, 'S'), ht(false, 'H'), bi(false, 'B'); Chain c = make(full, &sd, &ht, &bi);
    uint32_t n = 0; CHECK(!c.read("a", 0, b, 4)); CHECK(!c.size("a", n)); CHECK(!c.hasLast); }
  SECTION("size も同じ順で落ちる");
  { Fake sd(false, 'S'), ht(true, 'H', 100), bi(true, 'B', 5); Chain c = make(full, &sd, &ht, &bi);
    uint32_t n = 0; CHECK(c.size("a", n) && n == 100 && c.last == Route::Http); }
  { Fake sd(false, 'S'), ht(false, 'H'), bi(true, 'B', 5); Chain c = make(full, &sd, &ht, &bi);
    uint32_t n = 0; CHECK(c.size("a", n) && n == 5 && c.last == Route::Builtin); }
  SECTION("SD へ残すのは HTTP で全体を取ったときだけ");
  { Fake sd(false, 'S'), ht(true, 'H', 4), bi(true, 'B'); FakeSink k; Chain c = make(full, &sd, &ht, &bi, &k);
    CHECK(c.read("a", 0, b, 4) && k.puts == 1 && k.last == 4); }
  { Fake sd(false, 'S'), ht(true, 'H', 8), bi(true, 'B'); FakeSink k; Chain c = make(full, &sd, &ht, &bi, &k);
    CHECK(c.read("a", 0, b, 4) && k.puts == 0);   // 部分読み
    CHECK(c.read("a", 4, b, 4) && k.puts == 0); }
  { Fake sd(false, 'S'), ht(false, 'H'), bi(true, 'B', 4); FakeSink k; Chain c = make(full, &sd, &ht, &bi, &k);
    CHECK(c.read("a", 0, b, 4) && k.puts == 0); }   // 本体から取ったものは残さない
  { Fake sd(true, 'S', 4), ht(true, 'H', 4), bi(true, 'B'); FakeSink k; Chain c = make(full, &sd, &ht, &bi, &k);
    CHECK(c.read("a", 0, b, 4) && k.puts == 0); }   // SD から取れたなら残さない
  DONE();
}
