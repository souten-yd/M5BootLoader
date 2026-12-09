// マイクロ SD の保管庫の決まり（src/sdcat.h）の試験。
// 目的: SD の /apps/<id>/ の id が台帳（NVS のキー "O_<id>" は 15 文字まで）に入る形だけを通すこと、sha256 の読み方、
//   「同じなら写さずに起動・違えば写す」の判定が決まりどおりなこと。根拠は仕様（2026-12-06）。
#include "../src/sdcat.h"
#include "check.h"

using namespace sdcat;

int main() {
  SECTION("id");
  CHECK(validId("companion") && validId("chaoswatch") && validId("splashbox") && validId("a1") && validId("ab-c_d"));
  CHECK(!validId("") && !validId("Companion") && !validId("-a") && !validId("_a") && !validId("a b") && !validId("a/b") && !validId(".."));
  CHECK(validId("123456789012") && !validId("1234567890123"));   // 12 文字まで。"O_" を付けても 15 文字に収まる
  CHECK(std::string("O_").size() + 12 <= 15);

  SECTION("sha256");
  bool v;
  CHECK(normSha("", v).empty() && v);   // 任意
  std::string h(64, 'A');
  CHECK(normSha(h, v) == std::string(64, 'a') && v);
  CHECK(normSha(std::string(63, 'a'), v).empty() && !v);
  CHECK(normSha(std::string(63, 'a') + "g", v).empty() && !v);

  SECTION("決まり: 写すか・起動だけか");
  std::string a(64, 'a'), b(64, 'b');
  CHECK(decide(false, "", a) == Step::Copy);             // 本体に無い
  CHECK(decide(true, b, a) == Step::Copy);               // 中身が違う
  CHECK(decide(true, a, a) == Step::BootInstalled);      // 同じなら写さずに起動
  CHECK(decide(true, "", a) == Step::Copy);              // 照合できなければ写す（安全側）
  CHECK(decide(true, a, "") == Step::Copy);

  SECTION("SD の版が新しいか（更新あり）");
  CHECK(!needsUpdate(false, "", "", a, "2.0"));                       // 面に無い = 更新ではなく「SD だけ」
  CHECK(needsUpdate(true, a, "1.0", b, "1.0"));                       // sha256 が両方あれば、違えば更新（版が同じでも）
  CHECK(!needsUpdate(true, a, "2.0", a, "1.0"));                      // sha256 が同じなら更新なし（SD の版の文字が古くても）
  CHECK(needsUpdate(true, "", "1.0", b, "1.1"));                      // 面の sha256 が無ければ版で比べる
  CHECK(!needsUpdate(true, "", "1.1", b, "1.0") && !needsUpdate(true, "", "1.0", b, "1.0"));
  CHECK(needsUpdate(true, a, "1.0", "", "1.1") && !needsUpdate(true, a, "1.0", "", "1.0"));   // SD に sha256 が無ければ版で
  CHECK(!needsUpdate(true, a, "0.4.2", b, "0.4.0"));                  // SD の版が古ければ、sha が違っても入れ替えない（2026-12-09 CoreS3）
  CHECK(needsUpdate(true, a, "0.4.0", b, "0.4.2"));                   // SD の版が新しければ入れ替える

  SECTION("アイコン（base64 の 32×32 RGB565）");
  {
    std::string raw(2048, '\0');
    raw[0] = '\x34'; raw[1] = '\x12'; raw[2046] = '\xff'; raw[2047] = '\x7f';
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b64;
    for (size_t i = 0; i < raw.size(); i += 3) {
      uint32_t x = ((uint8_t)raw[i] << 16) | ((i + 1 < raw.size() ? (uint8_t)raw[i + 1] : 0) << 8) | (i + 2 < raw.size() ? (uint8_t)raw[i + 2] : 0);
      b64 += t[(x >> 18) & 63]; b64 += t[(x >> 12) & 63];
      b64 += i + 1 < raw.size() ? t[(x >> 6) & 63] : '='; b64 += i + 2 < raw.size() ? t[x & 63] : '=';
    }
    auto px = decodeIcon(b64);
    CHECK(px.size() == 1024 && px[0] == 0x1234 && px[1023] == 0x7fff && px[1] == 0);
    CHECK(decodeIcon("").empty() && decodeIcon("AAAA").empty() && decodeIcon("!!!!").empty());
    CHECK(decodeIcon(b64.substr(0, b64.size() - 8)).empty());   // 短い絵は使わない
  }
  CHECK(cmpVer("1.10", "1.9") > 0 && cmpVer("1.0", "1.0.0") == 0 && cmpVer("0.3.0", "0.4.0") < 0);

  SECTION("パス");
  CHECK(binPath("companion") == "/apps/companion/app.bin" && jsonPath("companion") == "/apps/companion/app.json");
  DONE();
}
