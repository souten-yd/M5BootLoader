// SD への転送の純粋な部品（src/xfer.h）の試験。
// 目的: SD の外へ出るパス（".." など）・作業用の .tmp への直書きを通さないこと、CRC32 が PC 側（zlib.crc32）と同じ値になること、
//   HTTP の最小の読み取り（要求行・ヘッダ・クエリ・%xx）と暗証番号が決まりどおりなこと。根拠: 仕様（2026-12-06）と zlib.crc32 の既知の値。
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

  SECTION("URL のデコード");
  std::string o;
  CHECK(urlDecode("/a%20b/%E3%81%82", o) && o == "/a b/\xE3\x81\x82");
  CHECK(!urlDecode("/a%2", o) && !urlDecode("/a%zz", o) && !urlDecode("%", o));
  CHECK(urlDecode("a+b", o, true) && o == "a b" && urlDecode("a+b", o, false) && o == "a+b");
  CHECK(urlDecode("%2e%2e", o) && o == "..");   // デコード後に okPath で弾く（先に弾かない）
  CHECK(!okPath("/x/" + o));

  SECTION("HTTP");
  Request r;
  CHECK(parseRequestLine("PUT /api/sd/apps/a/app.bin?x=1&y=%20z HTTP/1.1", r) && r.method == "PUT" && r.path == "/api/sd/apps/a/app.bin" && r.query == "x=1&y=%20z");
  CHECK(parseRequestLine("GET / HTTP/1.1", r) && r.path == "/" && r.query.empty());
  CHECK(!parseRequestLine("GET", r) && !parseRequestLine("GET /x", r) && !parseRequestLine("GET x HTTP/1.1", r) && !parseRequestLine(" /x HTTP/1.1", r) && !parseRequestLine("GET /x FTP/1", r));
  std::string n, val;
  CHECK(parseHeader("X-PIN:  123456 \r", n, val) && n == "x-pin" && val == "123456");
  CHECK(parseHeader("Content-Length: 10", n, val) && n == "content-length" && val == "10");
  CHECK(!parseHeader("nocolon", n, val) && !parseHeader(": x", n, val));
  CHECK(queryGet("a=1&name=%E3%81%82+b&c", "name", o) && o == "\xE3\x81\x82 b");
  CHECK(queryGet("a=1&c", "c", o) && o.empty() && !queryGet("a=1", "z", o));

  SECTION("命令の引数");
  std::string pp;
  uint32_t sz, cr;
  CHECK(parsePut("put /apps/a/app.bin 1234 cbf43926", pp, sz, cr) && pp == "/apps/a/app.bin" && sz == 1234 && cr == 0xCBF43926u);
  CHECK(parsePut("put /my files/a b.png 5 0", pp, sz, cr) && pp == "/my files/a b.png" && sz == 5 && cr == 0);   // 空白のある名前
  CHECK(!parsePut("put /a 12", pp, sz, cr) && !parsePut("put /a x 00", pp, sz, cr) && !parsePut("put /a 1 zz", pp, sz, cr) && !parsePut("put", pp, sz, cr));
  CHECK(argOf("ls /apps") == "/apps" && argOf("ls") == "" && argOf("rm   /a b") == "/a b");

  SECTION("暗証番号");
  CHECK(makePin(0) == "000000" && makePin(123456) == "123456" && makePin(1234567) == "234567" && makePin(1234567).size() == 6);
  CHECK(pinEq("123456", "123456") && !pinEq("123456", "123457") && !pinEq("12345", "123456") && !pinEq("", ""));

  SECTION("JSON のエスケープ");
  CHECK(jsonEsc("a\"b\\c\n") == "a\\\"b\\\\c\\u000a");
  DONE();
}
