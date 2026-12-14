// 機種ごとの目録の部品（src/boardq.h）の試験。
// 目的: 目録の要求と bin の取得に自分の機種（?board=）が付くこと・ControlDeck が付けた board= を二重にしないこと、
//   目録の項目のうち別の機種の版（board なしは StopWatch 用）を捨てること。
// 根拠: 2026-12-06 利用者「繋げた機器に対応するアプリだけ選択できるようにして」。StopWatch 用の bin を CoreS3 へ入れると
//   起動しない。board を知らない古い ControlDeck は ?board= を無視して StopWatch 用を返すので、受け取る側でも捨てる。
#include "../src/boardq.h"
#include "check.h"

using namespace boardq;

int main() {
  SECTION("board を付ける");
  CHECK(withBoard("http://h/api/v1/companion/device/apps", "cores3") == "http://h/api/v1/companion/device/apps?board=cores3");
  CHECK(withBoard("http://h/a/bin?x=1", "cores3") == "http://h/a/bin?x=1&board=cores3");
  CHECK(withBoard("http://h/a/bin?board=cores3", "cores3") == "http://h/a/bin?board=cores3");     // ControlDeck が付けた分
  CHECK(withBoard("http://h/a/bin?x=1&board=cores3", "cores3") == "http://h/a/bin?x=1&board=cores3");
  CHECK(withBoard("http://h/a/bin?myboard=1", "cores3") == "http://h/a/bin?myboard=1&board=cores3");  // 名前の一部は別物
  CHECK(withBoard("http://h/a/bin?", "stopwatch") == "http://h/a/bin?board=stopwatch");
  CHECK(withBoard("http://h/a#f", "cores3") == "http://h/a?board=cores3#f");
  CHECK(withBoard("http://h/a", "") == "http://h/a" && withBoard("http://h/a", nullptr) == "http://h/a");

  SECTION("常駐 M5OS の目録だけ kind=m5os を送る");
  CHECK(appCatalog("http://h/apps", "cores3", true) == "http://h/apps?board=cores3&kind=m5os");
  CHECK(appCatalog("http://h/apps", "stopwatch", true) == "http://h/apps?board=stopwatch&kind=m5os");
  CHECK(appCatalog("http://h/apps", "stopwatch", false) == "http://h/apps?board=stopwatch");
  CHECK(appCatalog("http://h/apps?x=1#f", "cores3", true) == "http://h/apps?x=1&board=cores3&kind=m5os#f");

  SECTION("自分の機種の項目だけ");
  CHECK(forBoard("cores3", "cores3") && !forBoard("cores3", "stopwatch"));
  CHECK(forBoard("", "stopwatch") && forBoard(nullptr, "stopwatch"));   // board なし＝古い ControlDeck＝StopWatch 用
  CHECK(!forBoard("", "cores3") && !forBoard(nullptr, "cores3"));
  CHECK(!forBoard("stopwatch", "cores3") && !forBoard("nope", "cores3"));
  DONE();
}
