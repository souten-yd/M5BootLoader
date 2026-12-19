// 起動の要求・sha256 の必須・取得の締め切り・置き場への写しの判断（src/osplan.h）の試験。
// 目的: (1) 従来の "<where>|<id>" が今まで通り読めること (2) Net の要求が往復し、壊れた物・sha256 の無い物を通さないこと
//   (3) 締め切りが大きさで伸びること (4) 写しの空きの判断が ELF + 256KB であること。
// 根拠: sha256 を照合しない ELF を実行すると、途中で切れた・書き換わった像がそのまま動く（2026-12-19 の起動の安定化の依頼）。
#include "../src/osplan.h"
#include "check.h"

using namespace osplan;

int main() {
  const std::string sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEF";

  SECTION("sha256 は 16 進 64 桁だけ");
  CHECK(validSha256(sha));
  CHECK(!validSha256(""));
  CHECK(!validSha256(sha.substr(1)));
  CHECK(!validSha256(sha + "0"));
  CHECK(!validSha256(std::string(63, 'a') + "g"));
  CHECK(lowerSha(sha) == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");

  SECTION("区画が空か（FAT を作り直してよいか）");
  {
    uint8_t blank[64], used[64];
    for (int i = 0; i < 64; i++) { blank[i] = 0xFF; used[i] = 0xFF; }
    used[63] = 0xEB;
    CHECK(allFF(blank, 64));
    CHECK(!allFF(used, 64));
    CHECK(!allFF(blank, 0) && !allFF(nullptr, 64));   // 読めなかったときは「空」と見なさない（作り直さない）
  }

  SECTION("締め切り");
  CHECK(deadlineMs(0) == 30000);
  CHECK(deadlineMs(1) == 50000);
  CHECK(deadlineMs(1u << 20) == 50000);
  CHECK(deadlineMs((1u << 20) + 1) == 70000);
  CHECK(deadlineMs(4u << 20) == 110000);

  SECTION("写しの空き");
  CHECK(canCache(1024 * 1024 + 256 * 1024, 1024 * 1024));
  CHECK(!canCache(1024 * 1024 + 256 * 1024 - 1, 1024 * 1024));
  CHECK(!canCache(100u << 20, 0));

  SECTION("従来の要求");
  uint8_t w = 9;
  std::string id;
  CHECK(decode("0|chaoshead", w, id, nullptr) && w == 0 && id == "chaoshead");
  CHECK(decode("1|dive", w, id, nullptr) && w == 1 && id == "dive");
  CHECK(!decode("", w, id, nullptr));
  CHECK(!decode("0|", w, id, nullptr));
  CHECK(!decode("|x", w, id, nullptr));
  CHECK(!decode("3|x", w, id, nullptr));
  CHECK(!decode("noseparator", w, id, nullptr));

  SECTION("Net の要求の往復");
  NetReq n;
  n.id = "dive"; n.sha = sha; n.size = 2345678; n.keep = 0; n.stack = 32768; n.version = "1.2.3"; n.color = "#112233"; n.name = "潜水|テスト"; n.url = "http://192.168.1.2:8000/api/v1/companion/device/apps/dive/elf?board=cores3&x=a|b";
  NetReq o;
  std::string enc = encodeNet(n);
  CHECK(decode(enc, w, id, &o));
  CHECK(w == kNet && id == "dive" && o.id == "dive" && o.size == 2345678 && o.keep == 0);
  CHECK(o.sha == lowerSha(sha));
  CHECK(o.url == n.url);   // url の中の '|' が残る
  CHECK(o.stack == 32768 && o.version == "1.2.3" && o.color == "#112233");
  CHECK(o.name == "潜水 テスト");   // 名前の '|' は空白にする（欄がずれない）
  n.keep = -1;
  CHECK(decode(encodeNet(n), w, id, &o) && o.keep == -1);

  SECTION("Net の不正な要求");
  NetReq bad = n;
  bad.sha = "";
  CHECK(!decode(encodeNet(bad), w, id, &o));      // sha256 が無い物は実行しない
  bad = n; bad.sha = "xyz";
  CHECK(!decode(encodeNet(bad), w, id, &o));
  bad = n; bad.size = 0;
  CHECK(!decode(encodeNet(bad), w, id, &o));      // 大きさ 0
  bad = n; bad.size = 7u << 20;
  CHECK(!decode(encodeNet(bad), w, id, &o));      // 上限（6MB）超え
  bad = n; bad.url = "";
  CHECK(!decode(encodeNet(bad), w, id, &o));
  bad = n; bad.id = "Bad Id";
  CHECK(!decode(encodeNet(bad), w, id, &o));
  CHECK(!decode("2|dive|" + sha, w, id, &o));     // 欄が足りない
  bad = n; bad.version = "";
  CHECK(!decode(encodeNet(bad), w, id, &o));      // 版が無い（app.json に書けない）
  bad = n; bad.name = "";
  CHECK(decode(encodeNet(bad), w, id, &o) && o.name == "dive");   // 名前が空なら id

  SECTION("シリアルの 1 行");
  CHECK(netLine(1200, 3400, 1048576, true, "stored") == "[os] net wifi=1200ms get=3400ms bytes=1048576 sha=ok cache=stored");
  DONE();
}
