// 目的: Wi-Fi の接続先を試す順（shim/launcher_wifi.h）を、全ての場合で確かめる。
// 根拠: docs/design.md 16 章の「予備の Wi-Fi」。予備なしは今のまま（スキャンしない前提で P だけ）。
//   予備あり: P 見え → P（失敗し S が見えていれば S）／S だけ見え → S だけ／どちらも見えない → P → S。
#include <vector>
#include "check.h"
#include "../shim/launcher_wifi.h"
using namespace launcher::wifi;

static std::vector<int> seq(const Order &o) { return std::vector<int>(o.idx, o.idx + o.n); }
using V = std::vector<int>;

int main() {
  SECTION("予備なし: 見えるかに関わらずプライマリだけ");
  for (int p = 0; p < 2; p++) for (int s = 0; s < 2; s++) CHECK(seq(order(false, p, s)) == V({Primary}));
  SECTION("予備あり: 順序");
  CHECK(seq(order(true, true, true)) == V({Primary, Secondary}));    // 両方見える
  CHECK(seq(order(true, true, false)) == V({Primary}));              // P だけ見える（S は見えないので試さない）
  CHECK(seq(order(true, false, true)) == V({Secondary}));            // S だけ見える
  CHECK(seq(order(true, false, false)) == V({Primary, Secondary})); // どちらも見えない（隠し SSID・スキャン失敗）
  SECTION("connectInOrder: 成功した接続先を返し、成功したら以降を試さない");
  {
    std::vector<int> tried;
    int r = connectInOrder(order(true, true, true), [&](int w) { tried.push_back(w); return w == Primary; });
    CHECK(r == Primary); CHECK(tried == V({Primary}));
  }
  {
    std::vector<int> tried;   // P 失敗 → S
    int r = connectInOrder(order(true, true, true), [&](int w) { tried.push_back(w); return w == Secondary; });
    CHECK(r == Secondary); CHECK(tried == V({Primary, Secondary}));
  }
  {
    std::vector<int> tried;   // P だけ見えて失敗 → S は試さず -1
    int r = connectInOrder(order(true, true, false), [&](int w) { tried.push_back(w); return false; });
    CHECK(r == -1); CHECK(tried == V({Primary}));
  }
  {
    std::vector<int> tried;   // S だけ見える → S だけ
    int r = connectInOrder(order(true, false, true), [&](int w) { tried.push_back(w); return true; });
    CHECK(r == Secondary); CHECK(tried == V({Secondary}));
  }
  {
    std::vector<int> tried;   // 全部失敗
    int r = connectInOrder(order(true, false, false), [&](int w) { tried.push_back(w); return false; });
    CHECK(r == -1); CHECK(tried == V({Primary, Secondary}));
  }
  {
    std::vector<int> tried;   // 予備なし・失敗 → P だけ試して -1
    int r = connectInOrder(order(false, false, true), [&](int w) { tried.push_back(w); return false; });
    CHECK(r == -1); CHECK(tried == V({Primary}));
  }
  DONE();
}
