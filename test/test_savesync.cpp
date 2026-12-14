// 目的: セーブの同期の純粋な部分（src/savesync.h）を host で確かめる。実機・NVS・HTTP は使わない。
// 根拠: docs/savesync.md 2 章（束 CDSV）・4 章（判断の表）。同じ中身は同じバイト列（sha256 で変わったかを見る）、壊れた束は書き戻さない、判断を間違えるとセーブを失う。
//   確かめること: 全 type の往復・鍵の順で同じバイト列・exclude・壊れた束の拒否・判断の表の全行・ossave の値の読み書き。
// 合格の条件: 失敗 0。
#include <string>
#include <vector>
#include "check.h"
#include "../src/savesync.h"
using namespace savesync;

static Entry E(uint8_t t, const char *k, std::vector<uint8_t> v) { Entry e; e.type = t; e.key = k; e.val = v; return e; }
static std::vector<Entry> sample() {
  return {E(U8, "a_u8", {7}), E(I8, "b_i8", {0xff}), E(U16, "c_u16", {1, 2}), E(I16, "d_i16", {3, 0x80}),
          E(U32, "e_u32", {1, 2, 3, 4}), E(I32, "f_i32", {0, 0, 0, 0x80}), E(U64, "g_u64", {1, 2, 3, 4, 5, 6, 7, 8}),
          E(I64, "h_i64", {8, 7, 6, 5, 4, 3, 2, 1}), E(Str, "i_str", {'h', 'i'}), E(Blob, "j_blob", {9, 8, 7, 6, 5}),
          E(Str, "k_empty", {})};
}
static Prev P(uint32_t rev, const char *sha) { Prev p; p.has = true; p.rev = rev; p.sha = sha; return p; }
static Remote R(uint32_t rev, const char *sha) { Remote r; r.exists = true; r.rev = rev; r.sha = sha; return r; }
static const char *A = "aaaaaaaaaaaaaaaa", *B = "bbbbbbbbbbbbbbbb", *C = "cccccccccccccccc";

int main() {
  SECTION("束の往復（全 type）");
  std::vector<uint8_t> b1;
  CHECK(build(sample(), {}, b1));
  CHECK(!memcmp(b1.data(), "CDSV", 4) && b1[4] == 1 && b1[5] == 0 && b1[6] == 11 && b1[7] == 0);
  CHECK(validate(b1.data(), b1.size()));
  std::vector<Entry> back;
  CHECK(parse(b1.data(), b1.size(), back));
  CHECK(back.size() == 11);
  auto s = sample();
  for (size_t i = 0; i < back.size(); i++) CHECK(back[i].type == s[i].type && back[i].key == s[i].key && back[i].val == s[i].val);

  SECTION("鍵の順に依らず同じバイト列");
  auto rev = sample();
  std::reverse(rev.begin(), rev.end());
  std::vector<uint8_t> b2;
  CHECK(build(rev, {}, b2));
  CHECK(b1 == b2);
  auto ch = sample();
  ch[0].val[0] = 8;
  std::vector<uint8_t> b3;
  CHECK(build(ch, {}, b3));
  CHECK(b3 != b1 && b3.size() == b1.size());

  SECTION("exclude");
  std::vector<uint8_t> b4;
  CHECK(build(sample(), {"a_u8", "i_str", "nonexistent"}, b4));
  CHECK(b4[6] == 9);
  std::vector<Entry> p4;
  CHECK(parse(b4.data(), b4.size(), p4) && p4.size() == 9 && p4[0].key == "b_i8");
  std::vector<uint8_t> b5;
  CHECK(build(sample(), {"a_u8", "b_i8", "c_u16", "d_i16", "e_u32", "f_i32", "g_u64", "h_i64", "i_str", "j_blob", "k_empty"}, b5));
  CHECK(b5.size() == 8 && b5[6] == 0 && validate(b5.data(), b5.size()));   // 空の束も形は正しい

  SECTION("Builder の拒否");
  uint8_t buf[256];
  { Builder b(buf, sizeof(buf)); CHECK(b.add(U8, "b", 1)); CHECK(!b.add(U8, "a", 1)); CHECK(b.finish() == 0); }   // 順序違反
  { Builder b(buf, sizeof(buf)); CHECK(b.add(U8, "a", 1)); CHECK(!b.add(U8, "a", 1)); }                           // 重複
  { Builder b(buf, sizeof(buf)); CHECK(!b.add(U32, "a", 2)); }                                                    // 幅
  { Builder b(buf, sizeof(buf)); CHECK(!b.add(0, "a", 1)); }
  { Builder b(buf, sizeof(buf)); CHECK(!b.add(U8, "", 1)); }
  { Builder b(buf, sizeof(buf)); CHECK(!b.add(U8, "0123456789abcdef", 1)); }                                      // 16 字
  { Builder b(buf, sizeof(buf)); CHECK(b.add(U8, "012345678901234", 1)); CHECK(b.finish() > 0); }               // 15 字
  { Builder b(buf, 64); CHECK(!b.add(Blob, "x", 100)); CHECK(b.finish() == 0); }                                  // 入れ物より大きい
  { std::vector<uint8_t> big(kMaxBundle + 1, 0); std::vector<Entry> v = {E(Blob, "x", big)}; std::vector<uint8_t> o; CHECK(!build(v, {}, o)); }

  SECTION("壊れた束を拒む");
  auto bad = [&](std::vector<uint8_t> v) { return !validate(v.data(), v.size()); };
  CHECK(validate(b1.data(), b1.size()));
  for (size_t cut = 0; cut < b1.size(); cut++) CHECK(!validate(b1.data(), cut));   // どこで切れても拒む
  { auto v = b1; v[0] = 'X'; CHECK(bad(v)); }
  { auto v = b1; v[4] = 2; CHECK(bad(v)); }
  { auto v = b1; v[5] = 1; CHECK(bad(v)); }
  { auto v = b1; v[6] = 12; CHECK(bad(v)); }                 // 件数が多い
  { auto v = b1; v[6] = 10; CHECK(bad(v)); }                 // 件数が少ない（余りが残る）
  { auto v = b1; v.push_back(0); CHECK(bad(v)); }            // 後ろの余り
  { auto v = b1; v[8] = 99; CHECK(bad(v)); }                 // 不正な type
  { auto v = b1; v[8] = 0; CHECK(bad(v)); }
  { auto v = b1; v[9] = 0; CHECK(bad(v)); }                  // 鍵の長さ 0
  { auto v = b1; v[9] = 40; CHECK(bad(v)); }                 // 鍵が長すぎ
  { auto v = b1; v[8 + 2 + 4] = 5; CHECK(bad(v)); }          // u8 の vlen が 5（vlen の最初のバイト）
  { std::vector<uint8_t> v = {'C', 'D', 'S', 'V', 1, 0, 2, 0, U8, 1, 'b', 1, 0, 0, 0, 1, U8, 1, 'a', 1, 0, 0, 0, 1}; CHECK(bad(v)); }   // 鍵が昇順でない
  { std::vector<uint8_t> v = {'C', 'D', 'S', 'V', 1, 0, 2, 0, U8, 1, 'a', 1, 0, 0, 0, 1, U8, 1, 'a', 1, 0, 0, 0, 1}; CHECK(bad(v)); }   // 重複
  { std::vector<uint8_t> v = {'C', 'D', 'S', 'V', 1, 0, 1, 0, Blob, 1, 'a', 0xff, 0xff, 0xff, 0xff}; CHECK(bad(v)); }                   // vlen が巨大（桁あふれ）
  { std::vector<uint8_t> v = {'C', 'D', 'S', 'V', 1, 0, 1, 0, U8, 2, 'a', 0, 1, 0, 0, 0, 1}; CHECK(bad(v)); }                           // 鍵に 0
  { std::vector<uint8_t> v(kMaxBundle + 1, 0); memcpy(v.data(), "CDSV", 4); v[4] = 1; CHECK(bad(v)); }                                   // 上限超え
  CHECK(!validate(nullptr, 0));
  std::vector<Entry> sink;
  CHECK(!parse((const uint8_t *)"CDSV", 4, sink));

  SECTION("ossave の値");
  CHECK(formatPrev(12, A) == "12:aaaaaaaaaaaaaaaa");
  Prev q = parsePrev("12:0123456789abcdef");
  CHECK(q.has && q.rev == 12 && q.sha == "0123456789abcdef");
  CHECK(parsePrev("0:0123456789abcdef").has);
  CHECK(!parsePrev("").has);
  CHECK(!parsePrev("12").has);
  CHECK(!parsePrev(":0123456789abcdef").has);
  CHECK(!parsePrev("x:0123456789abcdef").has);
  CHECK(!parsePrev("12:0123456789abcde").has);
  CHECK(!parsePrev("12:0123456789abcdeg").has);
  CHECK(!parsePrev("12:0123456789ABCDEF").has);
  CHECK(!parsePrev("99999999999:0123456789abcdef").has);
  CHECK(parsePrev(formatPrev(4294967295u, B)).rev == 4294967295u);
  CHECK(sha16Of("ABCDEF0123456789ffff") == "abcdef0123456789");
  CHECK(sha16Of("short").empty() && sha16Of("zzzzzzzzzzzzzzzzzz").empty());

  SECTION("判断の表");
  auto dec = [](const char *local, int keys, Prev p, Remote r) { return decide(local, keys, p, r); };
  Prev none;
  Remote nor;
  // 前回あり
  CHECK(dec(A, 3, P(5, A), R(5, A)).act == Act::None);                        // どちらも変わらない
  CHECK(dec(B, 3, P(5, A), R(5, A)).act == Act::Put);                         // 手元だけ
  CHECK(!dec(B, 3, P(5, A), R(5, A)).conflict);
  CHECK(dec(A, 3, P(5, A), R(6, B)).act == Act::Get);                         // ControlDeck だけ
  CHECK(dec(A, 3, P(5, A), R(6, A)).act == Act::Adopt);                       // rev だけ進み中身は同じ
  CHECK(dec(B, 3, P(5, A), R(6, C)).act == Act::PutForce);                    // 両方
  CHECK(dec(B, 3, P(5, A), R(6, C)).conflict);
  CHECK(dec(B, 3, P(5, A), R(6, B)).act == Act::Adopt);                       // 両方変わったが同じ中身
  CHECK(!dec(B, 3, P(5, A), R(6, B)).conflict);
  // 初めて
  CHECK(dec(A, 3, none, nor).act == Act::Put);                                // ControlDeck に無い
  CHECK(dec(A, 3, none, R(2, B)).act == Act::PutForce);                       // 手元に中身・ControlDeck にも有る
  CHECK(dec(A, 3, none, R(2, B)).conflict);
  CHECK(dec(A, 3, none, R(2, A)).act == Act::Adopt);                          // 同じ中身
  CHECK(dec(A, 0, none, R(2, B)).act == Act::Get);                            // 手元が空
  CHECK(!dec(A, 0, none, R(2, B)).conflict);
  CHECK(dec(A, 0, none, nor).act == Act::None);                               // どちらも空
  // 手元が空（前回あり）: 空の束で上書きしない
  CHECK(dec(A, 0, P(5, B), R(5, B)).act == Act::Get);
  CHECK(dec(A, 0, P(5, B), R(7, C)).act == Act::Get);
  CHECK(dec(A, 0, P(5, B), nor).act == Act::None);
  // ControlDeck から消えた
  CHECK(dec(A, 3, P(5, A), nor).act == Act::PutForce);
  CHECK(!dec(A, 3, P(5, A), nor).conflict);
  DONE();
}
