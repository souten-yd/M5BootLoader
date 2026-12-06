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

  SECTION("パス");
  CHECK(binPath("companion") == "/apps/companion/app.bin" && jsonPath("companion") == "/apps/companion/app.json");
  DONE();
}
