// SD への転送の純粋な部品（src/xfer.h）の試験。
// 目的: SD の外へ出るパス（".." など）・作業用の .tmp への直書きを通さないこと、CRC32 が PC 側（zlib.crc32）と同じ値になること、
//   USB シリアルの put の引数が読めること。根拠: 仕様（2026-12-06）と zlib.crc32 の既知の値。
//   （Wi-Fi 転送の HTTP・暗証番号の試験は、機能と一緒に 2026-12-06 に外した: ControlDeck の USB 登録に置き換え）
#include "../src/xfer.h"
#include "check.h"

using namespace xfer;

int main() {
  SECTION("パス");
  CHECK(okPath("/apps/companion/app.bin") && okPath("/ChaosHead/a.png") && okPath("/a"));
  CHECK(!okPath("") && !okPath("/") && !okPath("apps/a") && !okPath("/apps/../x") && !okPath("/..") && !okPath("/a/..") && !okPath("/a//b"));
  CHECK(!okPath("/a/") && !okPath("/a\\b") && !okPath("/a/b:c") && !okPath("/a/b*") && !okPath(std::string("/a/\x01")));
  CHECK(!okPath("/apps/a/app.bin.tmp"));   // .tmp は転送の作業用
  CHECK(okPath("/a/..b") == false);        // ".." を含む名前は一律に拒否（安全側）
  CHECK(!okPath("/" + std::string(130, 'a')));
  CHECK(okDir("/") && okDir("/apps") && okDir("/apps/") && !okDir("/apps/../") && !okDir("//"));
  CHECK(tmpOf("/a/b") == "/a/b.tmp");

  SECTION("CRC32（zlib.crc32 と同じ）");
  CHECK(crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);   // 標準の検査値
  CHECK(crc32((const uint8_t *)"", 0) == 0);
  uint32_t c = ~0u;
  c = crcUpdate(c, (const uint8_t *)"1234", 4);
  c = crcUpdate(c, (const uint8_t *)"56789", 5);
  CHECK(~c == 0xCBF43926u);   // 分けて流しても同じ

  SECTION("数の読み取り");
  uint32_t v;
  CHECK(parseHex32("cbf43926", v) && v == 0xCBF43926u && parseHex32("0", v) && v == 0);
  CHECK(!parseHex32("", v) && !parseHex32("123456789", v) && !parseHex32("xyz", v));
  CHECK(parseU32("4294967295", v) && v == 0xFFFFFFFFu && !parseU32("4294967296", v) && !parseU32("-1", v) && !parseU32("", v));

  SECTION("命令の引数");
  std::string pp;
  uint32_t sz, cr;
  CHECK(parsePut("put /apps/a/app.bin 1234 cbf43926", pp, sz, cr) && pp == "/apps/a/app.bin" && sz == 1234 && cr == 0xCBF43926u);
  CHECK(parsePut("put /my files/a b.png 5 0", pp, sz, cr) && pp == "/my files/a b.png" && sz == 5 && cr == 0);   // 空白のある名前
  CHECK(!parsePut("put /a 12", pp, sz, cr) && !parsePut("put /a x 00", pp, sz, cr) && !parsePut("put /a 1 zz", pp, sz, cr) && !parsePut("put", pp, sz, cr));
  CHECK(argOf("ls /apps") == "/apps" && argOf("ls") == "" && argOf("rm   /a b") == "/a b");

  DONE();
}
