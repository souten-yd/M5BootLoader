// 目的: 素材の道の順の規則（shim/launcher_plan.h）を全組み合わせで確かめる。
// 根拠: docs/app-guide.md 4.2。SD があれば SD → net ならストリーミング → 本体（必ず最後）。SD の無い機種は SD を含めない。
#include <initializer_list>
#include "check.h"
#include "../shim/launcher_plan.h"
using namespace launcher;

static bool is(const Plan &p, std::initializer_list<Route> want) {
  if (p.n != (int)want.size()) return false;
  int i = 0;
  for (Route r : want) if (p.r[i++] != r) return false;
  return true;
}

int main() {
  SECTION("機種に SD がある");
  CHECK(is(plan(true, true, true), {Route::Sd, Route::Http, Route::Builtin}));
  CHECK(is(plan(true, true, false), {Route::Sd, Route::Builtin}));
  CHECK(is(plan(true, false, true), {Route::Http, Route::Builtin}));
  CHECK(is(plan(true, false, false), {Route::Builtin}));
  SECTION("機種に SD が無い（sd が 1 でも使わない）");
  CHECK(is(plan(false, true, true), {Route::Http, Route::Builtin}));
  CHECK(is(plan(false, false, true), {Route::Http, Route::Builtin}));
  CHECK(is(plan(false, true, false), {Route::Builtin}));
  CHECK(is(plan(false, false, false), {Route::Builtin}));
  SECTION("本体は必ず最後");
  for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) for (int c = 0; c < 2; c++) {
    Plan p = plan(a, b, c);
    CHECK(p.n >= 1 && p.r[p.n - 1] == Route::Builtin);
  }
  DONE();
}
