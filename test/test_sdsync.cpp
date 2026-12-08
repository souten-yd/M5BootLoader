// 目的: SD の素材の差分更新（src/sdsync.h）の判断を host で確かめる。実機・SD・HTTP は使わない。
// 根拠: docs/design.md 20 章。目録は数千〜数万件になり得るので、全部を RAM に持たず、行の流れ（1 行ずつ）で検査・突き合わせる。
//   確かめること: パスの安全（.. や絶対パスで SD の外・記録を壊せない）・目録の検査（見出し・行・昇順・件数・合計）・
//   知らない key の無視・last=・差分（取る／消す／そのまま・記録に無いものは調べる）・行の流れを細かく切っても同じ結果・作業の見出し・空きと時間の見込み。
// 合格の条件: 失敗 0。
#include <string>
#include <vector>
#include "check.h"
#include "../src/sdsync.h"
using namespace sdsync;

static std::string hdr(int count, unsigned long bytes, const char *extra = "") {
  char b[256];
  snprintf(b, sizeof(b), "CDIDX1 count=%d bytes=%lu rev=0123456789abcdef root=/%s", count, bytes, extra);
  return b;
}
// 行の配列を「流れ」にする
struct Src {
  std::vector<Row> v;
  size_t i = 0;
  bool operator()(Row &r) { if (i >= v.size()) return false; r = v[i++]; return true; }
};
static Row R(const char *p, uint32_t s, uint32_t c) { Row r; r.path = p; r.size = s; r.crc = c; return r; }

int main() {
  SECTION("パスの安全");
  CHECK(validRel("ChaosHead/voice/index.bin"));
  CHECK(validRel("日本語/音 1.wav"));
  CHECK(!validRel(""));
  CHECK(!validRel("/etc/passwd"));
  CHECK(!validRel("../x"));
  CHECK(!validRel("a/../b"));
  CHECK(!validRel("a/./b"));
  CHECK(!validRel("a//b"));
  CHECK(!validRel("a/"));
  CHECK(!validRel("a\\b"));
  CHECK(!validRel("a:b"));
  CHECK(!validRel(std::string("a\x01") + "b"));
  CHECK(!validRel(std::string(kMaxRel + 1, 'a')));
  CHECK(validRel(std::string(kMaxRel, 'a')));
  CHECK(!validRel(".cdsync/x.idx"));
  CHECK(validRel("a/.cdsync"));          // 先頭の部品だけ守る
  CHECK(!validRel("a/b.bin.part"));
  CHECK(validRoot("/"));
  CHECK(validRoot("/apps/chaoshead/data"));
  CHECK(!validRoot(""));
  CHECK(!validRoot("apps"));
  CHECK(!validRoot("/apps/"));
  CHECK(!validRoot("/a/../b"));
  CHECK(joinRoot("/", "a/b") == "/a/b");
  CHECK(joinRoot("/apps/x", "a/b") == "/apps/x/a/b");
  CHECK(metaPath("/", "chaoshead", ".idx") == "/.cdsync/chaoshead.idx");
  CHECK(metaPath("/apps/x/data", "x", ".new") == "/apps/x/data/.cdsync/x.new");
  CHECK(validId("chaoshead") && validId("a-b_c") && !validId("") && !validId("-a") && !validId("A") && !validId("a/b"));
  CHECK(urlEncodePath("a/b c/日.bin") == "a/b%20c/%E6%97%A5.bin");
  CHECK(urlEncodePath("x-y_z.~") == "x-y_z.~");

  SECTION("見出し");
  Header h;
  CHECK(parseHeader(hdr(2, 30), h) == Err::Ok && h.count == 2 && h.bytes == 30 && h.rev == "0123456789abcdef" && h.root == "/" && h.last.empty());
  CHECK(parseHeader(hdr(2, 30, " last=voice/index.bin,voice/catalog.json,manifest.json,manifest.bin"), h) == Err::Ok && h.last.size() == 4 && h.last[0] == "voice/index.bin" && h.last[3] == "manifest.bin");
  CHECK(parseHeader(hdr(2, 30, " last="), h) == Err::Ok && h.last.empty());
  CHECK(parseHeader(hdr(2, 30, " future=abc last=a x=1"), h) == Err::Ok && h.last.size() == 1);   // 知らない key は無視
  CHECK(parseHeader(hdr(2, 30, " last=../a"), h) == Err::Last);
  CHECK(parseHeader("CDIDX2 count=1 bytes=1 rev=0123456789abcdef root=/", h) == Err::Header);
  CHECK(parseHeader("CDIDX1 count=1 bytes=1 rev=0123456789ABCDEF root=/", h) == Err::Rev);
  CHECK(parseHeader("CDIDX1 count=1 bytes=1 rev=0123 root=/", h) == Err::Rev);
  CHECK(parseHeader("CDIDX1 count=1 bytes=1 rev=0123456789abcdef root=/a/../b", h) == Err::Root);
  CHECK(parseHeader("CDIDX1 count=1 bytes=1 rev=0123456789abcdef", h) == Err::Header);
  CHECK(parseHeader("CDIDX1 count=x bytes=1 rev=0123456789abcdef root=/", h) == Err::Count);
  CHECK(parseHeader("CDIDX1 count=999999999 bytes=1 rev=0123456789abcdef root=/", h) == Err::Count);
  {
    std::string many = " last=";
    for (int i = 0; i < 17; i++) many += (i ? "," : "") + std::string("f") + std::to_string(i);
    CHECK(parseHeader(hdr(1, 1, many.c_str()), h) == Err::Last);
  }

  SECTION("行");
  Row r;
  CHECK(parseRow("12 0000abcd a/b.bin", r) == Err::Ok && r.size == 12 && r.crc == 0xabcd && r.path == "a/b.bin");
  CHECK(parseRow("0 00000000 a b/c d.txt", r) == Err::Ok && r.path == "a b/c d.txt");   // 空白を含むパス
  CHECK(parseRow("12 0000ABCD a", r) == Err::Row);     // crc は小文字
  CHECK(parseRow("12 abcd a", r) == Err::Row);
  CHECK(parseRow("-1 0000abcd a", r) == Err::Row);
  CHECK(parseRow("12 0000abcd ../a", r) == Err::Path);
  CHECK(parseRow("12 0000abcd /a", r) == Err::Path);
  CHECK(parseRow("12", r) == Err::Row);
  CHECK(parseRow(std::string("1 00000000 ") + std::string(kMaxLine, 'a'), r) == Err::TooLong);
  CHECK(formatRow(R("a/b", 5, 0x1f)) == "5 0000001f a/b");

  SECTION("目録の検査（行の流れ）");
  auto validate = [&](const std::vector<std::string> &lines) {
    IndexValidator v;
    for (auto &l : lines) if (!v.feedLine(l)) return v.err;
    return v.finish();
  };
  CHECK(validate({hdr(2, 30), "10 00000001 a", "20 00000002 b"}) == Err::Ok);
  CHECK(validate({hdr(0, 0)}) == Err::Ok);
  CHECK(validate({hdr(2, 30), "10 00000001 b", "20 00000002 a"}) == Err::Order);
  CHECK(validate({hdr(2, 30), "10 00000001 a", "20 00000002 a"}) == Err::Order);   // 重複
  CHECK(validate({hdr(3, 30), "10 00000001 a", "20 00000002 b"}) == Err::Count);   // 足りない
  CHECK(validate({hdr(1, 30), "10 00000001 a", "20 00000002 b"}) == Err::Count);   // 多い
  CHECK(validate({hdr(2, 31), "10 00000001 a", "20 00000002 b"}) == Err::Bytes);
  CHECK(validate({hdr(1, 10), "10 00000001 ../a"}) == Err::Path);
  CHECK(validate({"10 00000001 a"}) == Err::Header);
  CHECK(validate({hdr(1, 10), "10 00000001 a", ""}) == Err::Ok);   // 末尾の空行は許す

  SECTION("行の切り出し（どこで切っても同じ）");
  {
    std::string body = hdr(2, 30) + "\n10 00000001 a\r\n20 00000002 b\n";
    for (size_t step : {1u, 2u, 3u, 7u, 1000u}) {
      LineSplitter sp;
      IndexValidator v;
      bool ok = true;
      for (size_t i = 0; i < body.size() && ok; i += step)
        ok = sp.feed((const uint8_t *)body.data() + i, std::min(step, body.size() - i), [&](const std::string &l) { return v.feedLine(l); });
      CHECK(ok && v.finish() == Err::Ok && v.rows == 2);
    }
    LineSplitter sp;   // 改行の無い最後の行
    std::vector<std::string> got;
    std::string t = "x\ny";
    sp.feed((const uint8_t *)t.data(), t.size(), [&](const std::string &l) { got.push_back(l); return true; });
    sp.finish([&](const std::string &l) { got.push_back(l); return true; });
    CHECK(got.size() == 2 && got[1] == "y");
    LineSplitter sp2;   // 長すぎる 1 行は止める
    std::string big(kMaxLine * 8 + 5, 'a');
    CHECK(!sp2.feed((const uint8_t *)big.data(), big.size(), [&](const std::string &) { return true; }));
  }

  SECTION("差分");
  {
    Src prev, next;
    prev.v = {R("a", 1, 1), R("b", 2, 2), R("c", 3, 3), R("e", 5, 5)};
    next.v = {R("a", 1, 1), R("b", 2, 9), R("d", 4, 4), R("e", 5, 5), R("f", 6, 6)};
    std::vector<std::pair<Ev, std::string>> out;
    CHECK(mergeDiff(prev, next, [&](Ev e, const Row &x) { out.push_back({e, x.path}); }) == Err::Ok);
    CHECK(out.size() == 6);
    CHECK(out[0] == std::make_pair(Ev::Same, std::string("a")));
    CHECK(out[1] == std::make_pair(Ev::Fetch, std::string("b")));    // crc が違う
    CHECK(out[2] == std::make_pair(Ev::Delete, std::string("c")));   // 新しい目録に無い（前回の記録にあったものだけ）
    CHECK(out[3] == std::make_pair(Ev::Probe, std::string("d")));    // 記録に無い
    CHECK(out[4] == std::make_pair(Ev::Same, std::string("e")));
    CHECK(out[5] == std::make_pair(Ev::Probe, std::string("f")));
  }
  {   // size だけ違う
    Src prev, next;
    prev.v = {R("a", 1, 1)};
    next.v = {R("a", 2, 1)};
    Ev got = Ev::Same;
    mergeDiff(prev, next, [&](Ev e, const Row &) { got = e; });
    CHECK(got == Ev::Fetch);
  }
  {   // 記録が無い（初回）: 全部 Probe。消すものは無い（記録に無いファイルには触れない）
    Src prev, next;
    next.v = {R("a", 1, 1), R("b", 2, 2)};
    int probe = 0, del = 0;
    mergeDiff(prev, next, [&](Ev e, const Row &) { probe += e == Ev::Probe; del += e == Ev::Delete; });
    CHECK(probe == 2 && del == 0);
  }
  {   // 新しい目録が空: 記録にあったものだけ消す
    Src prev, next;
    prev.v = {R("a", 1, 1)};
    int del = 0;
    mergeDiff(prev, next, [&](Ev e, const Row &) { del += e == Ev::Delete; });
    CHECK(del == 1);
  }
  {   // 昇順でない流れは拒む
    Src prev, next;
    next.v = {R("b", 1, 1), R("a", 1, 1)};
    CHECK(mergeDiff(prev, next, [&](Ev, const Row &) {}) == Err::Order);
    Src prev2, next2;
    prev2.v = {R("b", 1, 1), R("a", 1, 1)};
    CHECK(mergeDiff(prev2, next2, [&](Ev, const Row &) {}) == Err::Order);
  }
  {   // バイト順（UTF-8）で突き合わせる: "Z" < "a" < "日"
    Src prev, next;
    prev.v = {R("Z", 1, 1), R("a", 1, 1), R("日", 1, 1)};
    next.v = prev.v;
    int same = 0;
    CHECK(mergeDiff(prev, next, [&](Ev e, const Row &) { same += e == Ev::Same; }) == Err::Ok);
    CHECK(same == 3);
  }
  {   // 大きな目録（4218 件）の突き合わせが線形で終わる
    Src prev, next;
    for (int i = 0; i < 4218; i++) { char b[32]; snprintf(b, sizeof(b), "f/%05d.bin", i); prev.v.push_back(R(b, i, i)); next.v.push_back(R(b, i, i + (i % 100 == 0))); }
    int fetch = 0, same = 0;
    mergeDiff(prev, next, [&](Ev e, const Row &) { fetch += e == Ev::Fetch; same += e == Ev::Same; });
    CHECK(fetch == 43 && same == 4218 - 43);
  }

  SECTION("作業の見出し");
  {
    Work w;
    w.rev = "0123456789abcdef"; w.root = "/apps/x/data"; w.files = 12; w.bytes = 3000000000ull; w.body = 10; w.dels = 3; w.delBytes = 77;
    Work v;
    CHECK(parseWork(encodeWork(w), v) && v.rev == w.rev && v.root == w.root && v.files == 12 && v.bytes == 3000000000ull && v.body == 10 && v.dels == 3 && v.delBytes == 77);
    CHECK(!parseWork("CDWORK1 rev=0123456789abcdef", v));
    CHECK(!parseWork("garbage", v));
    w.body = 13;
    CHECK(!parseWork(encodeWork(w), v));   // body > files
  }

  SECTION("空きと時間");
  CHECK(spaceOk(600ull << 20, 532ull << 20, 0));
  CHECK(!spaceOk(534ull << 20, 532ull << 20, 0));     // 余裕（4MB）が残らない
  CHECK(spaceOk(534ull << 20, 532ull << 20, 10ull << 20));   // 消して空く分
  CHECK(estimateSec(4218, 532ull << 20) > 600 && estimateSec(4218, 532ull << 20) < 3600);
  CHECK(estimateSec(0, 0) == 0);
  CHECK(remainingSec(0, 0, 0, 10, 1000000) == estimateSec(10, 1000000));    // 測れる前は見込み
  CHECK(remainingSec(10000, 5, 500000, 10, 1000000) > 0);
  CHECK(remainingSec(10000, 10, 1000000, 10, 1000000) == 0);
  DONE();
}
